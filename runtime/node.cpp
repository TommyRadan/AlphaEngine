// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/node.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <optional>
#include <string>

#include <core/log.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>

namespace
{
    // Source of world-matrix stamps (see node::world_version). Starts at 1:
    // a stamp of 0 means "recompute".
    std::atomic<uint64_t> g_next_world_version{1};

    // Counts the changes of parent of every node in the process.
    std::atomic<uint64_t> g_link_changes{0};

    // Counts the changes of parent and of effective-active state of every
    // node in the process (see node::structure_version).
    std::atomic<uint64_t> g_structure_changes{0};
} // namespace

uint64_t runtime::node::change_epoch() noexcept
{
    // Both counters only grow, so their sum moves with either.
    return core::transform::latest_version() + g_link_changes.load(std::memory_order_relaxed);
}

uint64_t runtime::node::structure_version() noexcept
{
    return g_structure_changes.load(std::memory_order_relaxed);
}

runtime::node::node()
    : m_parent{nullptr}, m_child_holes{0}, m_sibling_index{0}, m_name_prev{nullptr}, m_name_next{nullptr},
      m_store{nullptr}, m_owning_scene{nullptr}, m_pool_slot{0}, m_world_version{0}, m_seen_local_version{0},
      m_seen_parent_version{0}, m_world_checked{0}, m_active{true}, m_effective_active{true}, m_destroy_pending{false}
{
    m_handle = node_registry::acquire(*this);
}

runtime::node::~node()
{
    // A node dying mid-traversal is the one mutation that cannot be deferred:
    // the parent's child list is being walked. Nothing to do but say so.
    reject_during_traversal("~node");

    // Drop out of the scene's name index while the store is still reachable.
    unindex_name();

    // Free this node's components before anything else; the store outlives the
    // node, so leaving handles dangling would leak pooled slots.
    release_components();

    // Whoever holds a handle to this node now reads it as gone.
    node_registry::release(m_handle);

    // Detach from the parent so its child list never references freed memory.
    detach_from_parent();

    // Orphan the children back to world space; they outlive this node and must
    // not keep pointing at it. As roots they answer to their own active flag.
    compact_children();
    std::vector<node*> children;
    children.swap(m_children);
    for (node* child : children)
    {
        child->m_parent = nullptr;
        child->invalidate_world();
        child->refresh_active(true);
    }
}

void runtime::node::add(node& child)
{
    if (child.m_parent == this)
    {
        return;
    }

    // Linking an ancestor (or this node) below itself would close a cycle and
    // send every world-matrix walk into an infinite loop.
    for (const node* ancestor = this; ancestor != nullptr; ancestor = ancestor->m_parent)
    {
        if (ancestor == &child)
        {
            LOG_ERR("runtime::node::add: '%s' is '%s' or one of its ancestors; refusing to create a cycle",
                    child.m_name.c_str(),
                    m_name.c_str());
            return;
        }
    }

    if (reject_during_traversal("add"))
    {
        defer([this, &child] { add(child); });
        return;
    }

    // A node lives under a single parent at a time; pull it off any previous
    // one before re-linking. The active state is settled once, below, against
    // the new parent rather than bouncing through world space first.
    child.detach_from_parent();

    child.m_parent = this;
    child.invalidate_world();
    // The subtree draws its components from this scene's store. A child that
    // already carries components in another store has them moved across.
    if (m_store != nullptr && child.m_store != m_store)
    {
        child.set_store(m_store);
    }
    // Closing the holes before a push keeps the list at most twice the
    // number of children, however many come and go.
    if (m_child_holes * 2 > m_children.size())
    {
        compact_children();
    }
    child.m_sibling_index = static_cast<uint32_t>(m_children.size());
    m_children.push_back(&child);

    // The child subtree inherits this node's effective-active state, so a node
    // moved under a disabled parent hides (and shows again under an enabled one).
    child.refresh_active(m_effective_active);
}

void runtime::node::insert(node& child, std::size_t index)
{
    if (reject_during_traversal("insert"))
    {
        defer([this, &child, index] { insert(child, index); });
        return;
    }

    add(child);
    if (child.m_parent != this)
    {
        return;
    }
    compact_children();
    const std::size_t from = child.m_sibling_index;
    const std::size_t to = std::min(index, m_children.size() - 1);
    if (from == to)
    {
        return;
    }
    const auto first = m_children.begin();
    using difference = std::vector<node*>::difference_type;
    if (to < from)
    {
        std::rotate(first + static_cast<difference>(to),
                    first + static_cast<difference>(from),
                    first + static_cast<difference>(from) + 1);
    }
    else
    {
        std::rotate(first + static_cast<difference>(from),
                    first + static_cast<difference>(from) + 1,
                    first + static_cast<difference>(to) + 1);
    }
    for (std::size_t i = std::min(from, to); i <= std::max(from, to); ++i)
    {
        m_children[i]->m_sibling_index = static_cast<uint32_t>(i);
    }
    // The walk visits children in this order, so it is taken again.
    g_structure_changes.fetch_add(1, std::memory_order_relaxed);
}

void runtime::node::remove(node& child)
{
    if (child.m_parent != this)
    {
        return;
    }

    if (reject_during_traversal("remove"))
    {
        defer([this, &child] { remove(child); });
        return;
    }

    child.detach_from_parent();
    // Back in world space the child is a root: effectively active whenever its
    // own flag is, no matter what the parent it just left was.
    child.refresh_active(true);
}

void runtime::node::detach_from_parent()
{
    if (m_parent == nullptr)
    {
        return;
    }
    // A hole rather than an erase: the later siblings keep their places, so
    // this is O(1) however many children the parent has.
    m_parent->m_children[m_sibling_index] = nullptr;
    ++m_parent->m_child_holes;
    m_parent = nullptr;
    invalidate_world();
}

runtime::node* runtime::node::parent() const noexcept
{
    return m_parent;
}

std::size_t runtime::node::sibling_index() const noexcept
{
    if (m_parent == nullptr)
    {
        return 0;
    }
    m_parent->compact_children();
    return m_sibling_index;
}

const std::vector<runtime::node*>& runtime::node::children() const noexcept
{
    compact_children();
    return m_children;
}

void runtime::node::compact_children() const noexcept
{
    if (m_child_holes == 0)
    {
        return;
    }
    uint32_t kept = 0;
    for (node* child : m_children)
    {
        if (child != nullptr)
        {
            child->m_sibling_index = kept;
            m_children[kept++] = child;
        }
    }
    m_children.resize(kept);
    m_child_holes = 0;
}

core::math::mat4 runtime::node::world_matrix() const
{
    settle_world();
    return m_world;
}

uint64_t runtime::node::world_version() const
{
    settle_world();
    return m_world_version;
}

void runtime::node::settle_world() const
{
    // Nothing anywhere has changed since this node was last checked: its
    // cache, and every ancestor's, still stands.
    const uint64_t epoch = change_epoch();
    if (m_world_checked == epoch && m_world_version != 0)
    {
        return;
    }

    const uint64_t local_version = transform.get_version();
    if (m_parent == nullptr)
    {
        if (m_world_version == 0 || m_seen_local_version != local_version || m_seen_parent_version != 0)
        {
            m_world = transform.get_transform_matrix();
            m_seen_local_version = local_version;
            m_seen_parent_version = 0;
            m_world_version = g_next_world_version.fetch_add(1, std::memory_order_relaxed);
        }
    }
    else
    {
        // The parent first: it takes a fresh stamp if it, or an ancestor,
        // moved, which the comparison below catches. A parent checked at
        // this epoch already (the propagation pass goes parents first)
        // returns at once.
        m_parent->settle_world();
        if (m_world_version == 0 || m_seen_local_version != local_version ||
            m_seen_parent_version != m_parent->m_world_version)
        {
            m_world = m_parent->m_world * transform.get_transform_matrix();
            m_seen_local_version = local_version;
            m_seen_parent_version = m_parent->m_world_version;
            m_world_version = g_next_world_version.fetch_add(1, std::memory_order_relaxed);
        }
    }
    m_world_checked = epoch;
}

void runtime::node::invalidate_world() noexcept
{
    m_world_version = 0;
    g_link_changes.fetch_add(1, std::memory_order_relaxed);
    g_structure_changes.fetch_add(1, std::memory_order_relaxed);
}

void runtime::node::update_subtree()
{
    // A disabled node — or one under a disabled ancestor — freezes its whole
    // subtree: no component updates run.
    if (!m_effective_active)
    {
        return;
    }

    // on_update hooks may not restructure the lists being walked here; the
    // scope makes the immediate APIs assert (debug) or defer (release).
    scene::traversal_scope traversal{scene()};

    if (m_store != nullptr)
    {
        // Over a copy of the components there before the walk (a hook may
        // add one to this node, which waits for the next walk), in the
        // store's per-type update order rather than the order they were
        // added in.
        std::vector<uint32_t> types = m_component_order;
        const component_store& store = *m_store;
        std::sort(types.begin(), types.end(), [&store](uint32_t a, uint32_t b) { return store.runs_before(a, b); });
        for (const uint32_t type : types)
        {
            m_store->update(type, component_handle_of(type), *this);
        }
    }

    for (node* child : children())
    {
        child->update_subtree();
    }
}

void runtime::node::set_store(component_store* store)
{
    if (store != m_store)
    {
        if (m_store != nullptr && !m_component_order.empty())
        {
            if (store == nullptr)
            {
                // Components cannot exist without a pool to live in.
                release_components();
            }
            else
            {
                for (const uint32_t type : m_component_order)
                {
                    m_component_index[type] = m_store->migrate(type, m_component_index[type], *store);
                }
            }
        }
        // The name index is per scene: leave the old one, join the new one.
        unindex_name();
        m_store = store;
        index_name();

        // A scene-owned node belongs to the scene it is linked into, so the
        // scene it came from can go without taking it along.
        if (runtime::scene* linked = scene(); linked != nullptr && m_owning_scene != nullptr)
        {
            linked->take_ownership(*this);
        }
    }

    // The whole subtree lives in one scene: hand the store down, migrating
    // any descendant that was scoped elsewhere.
    for (node* child : children())
    {
        child->set_store(store);
    }
}

runtime::component_store* runtime::node::store() const noexcept
{
    return m_store;
}

runtime::scene* runtime::node::scene() const noexcept
{
    return m_store != nullptr ? m_store->scene() : nullptr;
}

runtime::scene* runtime::node::owning_scene() const noexcept
{
    return m_owning_scene;
}

bool runtime::node::is_destroy_pending() const noexcept
{
    return m_destroy_pending;
}

runtime::node_handle runtime::node::handle() const noexcept
{
    return m_handle;
}

void runtime::node::remove_all_components()
{
    if (m_component_order.empty())
    {
        return;
    }
    if (reject_during_traversal("remove_all_components"))
    {
        defer([this] { remove_all_components(); });
        return;
    }
    release_components();
}

void runtime::node::remove_component(uint32_t type)
{
    const component_handle handle = component_handle_of(type);
    if (!handle.valid())
    {
        return;
    }
    if (reject_during_traversal("remove_component"))
    {
        defer([this, type] { remove_component(type); });
        return;
    }
    if (m_store != nullptr)
    {
        m_store->erase(type, handle);
    }
    forget_component(type);
}

std::vector<std::type_index> runtime::node::component_types() const
{
    std::vector<std::type_index> types;
    types.reserve(m_component_order.size());
    for (const uint32_t type : m_component_order)
    {
        types.push_back(component_type_info(type));
    }
    return types;
}

void runtime::node::copy_components_from(node& source)
{
    if (source.m_store == nullptr || m_store == nullptr)
    {
        return;
    }
    const type_registry& registry = default_type_registry();
    // What a copy's factories and setters work through: the engine of the
    // scene the copy is made in, as a scene load into it would use.
    const engine_services* services = services_of(*this);
    for (const uint32_t type : source.m_component_order)
    {
        if (type == component_type_id<behavior_component>())
        {
            const behavior_component* holder = source.get_component<behavior_component>();
            std::optional<behavior_component> copy =
                holder != nullptr ? holder->clone(services) : std::optional<behavior_component>{};
            if (copy.has_value())
            {
                add_component(std::move(*copy));
            }
            continue;
        }

        // A registered component is copied field by field through the
        // registry: built by its factory, given the source's fields, then
        // attached as add_component attaches.
        const type_info* registered = registry.find(component_type_info(type));
        if (registered != nullptr && registered->category == type_category::component)
        {
            const void* original = registered->find(source);
            const std::string refused =
                registered->uncopyable_reason ? registered->uncopyable_reason(original) : std::string{};
            if (!refused.empty())
            {
                LOG_WRN("runtime::node: %s left off the clone of '%s': %s",
                        registered->name.c_str(),
                        source.m_name.c_str(),
                        refused.c_str());
                continue;
            }
            registered->attach(*this,
                               [&](void* copy)
                               {
                                   if (!registered->copy(original, copy, services))
                                   {
                                       LOG_WRN("runtime::node: a field of %s could not be copied to the clone of '%s'",
                                               registered->name.c_str(),
                                               source.m_name.c_str());
                                   }
                                   return true;
                               });
            continue;
        }

        component_handle handle = source.m_store->clone_into(
            type, source.component_handle_of(type), *m_store, component_store::owner_record{this, &m_visit});
        if (!handle.valid())
        {
            continue;
        }
        // Record first, then attach, then hide if disabled: the order
        // add_component uses, so on_attach sees the node as it will be.
        record_component(type, handle);
        m_store->attach(type, handle, *this);
        if (!m_effective_active)
        {
            m_store->set_active(type, handle, *this, false);
        }
    }
}

void runtime::node::release_components()
{
    if (m_store != nullptr)
    {
        for (const uint32_t type : m_component_order)
        {
            m_store->erase(type, component_handle_of(type));
        }
    }
    m_component_order.clear();
    m_component_index.clear();
}

void runtime::node::record_component(uint32_t type, component_handle handle)
{
    if (type >= m_component_index.size())
    {
        m_component_index.resize(static_cast<std::size_t>(type) + 1);
    }
    m_component_index[type] = handle;
    m_component_order.push_back(type);
}

void runtime::node::forget_component(uint32_t type)
{
    if (type < m_component_index.size())
    {
        m_component_index[type] = component_handle{};
    }
    m_component_order.erase(std::remove(m_component_order.begin(), m_component_order.end(), type),
                            m_component_order.end());
}

const core::string_id& runtime::node::name() const noexcept
{
    return m_name;
}

void runtime::node::set_name(core::string_id name)
{
    if (name == m_name)
    {
        return;
    }
    unindex_name();
    m_name = name;
    index_name();
}

void runtime::node::index_name()
{
    if (runtime::scene* owner = scene())
    {
        owner->index_name(*this);
    }
}

void runtime::node::unindex_name()
{
    if (runtime::scene* owner = scene())
    {
        owner->unindex_name(*this);
    }
}

runtime::node* runtime::node::find(core::string_id target)
{
    if (m_name == target)
    {
        return this;
    }
    for (node* child : children())
    {
        if (node* found = child->find(target))
        {
            return found;
        }
    }
    return nullptr;
}

core::math::vec3 runtime::node::world_position() const
{
    const core::math::mat4 world = world_matrix();
    return core::math::vec3{world.m[12], world.m[13], world.m[14]};
}

void runtime::node::set_world_position(const core::math::vec3& world_position)
{
    // local = inverse(parent_world) * world_position (as a point).
    if (m_parent == nullptr)
    {
        transform.set_position(world_position);
        return;
    }
    const core::math::mat4 parent_inverse = core::math::inverse(m_parent->world_matrix());
    const core::math::vec4 local = parent_inverse * core::math::vec4{world_position, 1.0f};
    transform.set_position(core::math::vec3{local.x, local.y, local.z});
}

void runtime::node::look_at(const core::math::vec3& target, const core::math::vec3& up)
{
    // Re-express the world-space target in the node's local frame, then defer to
    // the transform's local look_at. Exact when ancestors are unrotated.
    if (m_parent == nullptr)
    {
        transform.look_at(target, up);
        return;
    }
    const core::math::mat4 parent_inverse = core::math::inverse(m_parent->world_matrix());
    const core::math::vec4 local_target = parent_inverse * core::math::vec4{target, 1.0f};
    transform.look_at(core::math::vec3{local_target.x, local_target.y, local_target.z}, up);
}

bool runtime::node::is_active() const noexcept
{
    return m_active;
}

bool runtime::node::is_effective_active() const noexcept
{
    return m_effective_active;
}

void runtime::node::set_active(bool active)
{
    if (active == m_active)
    {
        return;
    }
    if (reject_during_traversal("set_active"))
    {
        defer([this, active] { set_active(active); });
        return;
    }
    m_active = active;
    const bool parent_effective = m_parent != nullptr ? m_parent->m_effective_active : true;
    refresh_active(parent_effective);
}

void runtime::node::refresh_active(bool parent_effective)
{
    const bool effective = parent_effective && m_active;
    if (effective == m_effective_active)
    {
        // No change here means no change downstream either.
        return;
    }
    m_effective_active = effective;
    g_structure_changes.fetch_add(1, std::memory_order_relaxed);

    // on_active_changed hooks run against the lists walked below, so they are
    // held to the same no-structural-mutation rule as on_update.
    scene::traversal_scope traversal{scene()};

    if (m_store != nullptr)
    {
        // As update_subtree: a component a hook adds here already matches
        // the new state (add_component hides it on an inactive node).
        const std::size_t count = m_component_order.size();
        for (std::size_t i = 0; i < count; ++i)
        {
            const uint32_t type = m_component_order[i];
            m_store->set_active(type, component_handle_of(type), *this, effective);
        }
    }

    for (node* child : children())
    {
        child->refresh_active(effective);
    }
}

bool runtime::node::reject_during_traversal(const char* operation) const
{
    const runtime::scene* owner = scene();
    if (owner == nullptr || !owner->is_traversing())
    {
        return false;
    }
    LOG_ERR("runtime::node::%s on '%s': called from inside a scene traversal (on_update / on_active_changed). "
            "The call is deferred to the end of scene::update; use scene::defer_* to make that explicit",
            operation,
            m_name.c_str());
    assert(false && "runtime::node: structural mutation from inside a scene traversal");
    return true;
}

void runtime::node::defer(std::function<void()> command)
{
    runtime::scene* owner = scene();
    if (owner == nullptr)
    {
        LOG_ERR("runtime::node::defer on '%s': node belongs to no scene; command dropped", m_name.c_str());
        return;
    }
    owner->defer(std::move(command));
}
