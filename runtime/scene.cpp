// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/scene.hpp>

#include <array>
#include <memory>
#include <optional>
#include <unordered_set>
#include <utility>

#include <core/log.hpp>

#if defined(__SANITIZE_ADDRESS__)
#define ALPHA_NODE_POOL_POISON 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define ALPHA_NODE_POOL_POISON 1
#endif
#endif

#if defined(ALPHA_NODE_POOL_POISON)
#include <sanitizer/asan_interface.h>
#endif

namespace
{
    // Marks the storage of a free node slot unaddressable under
    // AddressSanitizer (a no-op otherwise), so touching a freed node is
    // reported even though its page stays allocated.
    void poison_slot([[maybe_unused]] void* slot, [[maybe_unused]] std::size_t size)
    {
#if defined(ALPHA_NODE_POOL_POISON)
        ASAN_POISON_MEMORY_REGION(slot, size);
#endif
    }

    void unpoison_slot([[maybe_unused]] void* slot, [[maybe_unused]] std::size_t size)
    {
#if defined(ALPHA_NODE_POOL_POISON)
        ASAN_UNPOISON_MEMORY_REGION(slot, size);
#endif
    }

    // Frees the components of @p target and every node below it. The links
    // are left intact so the subtree stays a coherent unit for its owner to
    // release (or reuse).
    void release_subtree_components(runtime::node& target)
    {
        target.remove_all_components();
        for (runtime::node* child : target.children())
        {
            release_subtree_components(*child);
        }
    }

    // Copies the local pose (not the parent link) of one transform onto another.
    void copy_pose(const runtime::node& source, runtime::node& target)
    {
        target.transform.set_position(source.transform.get_position());
        target.transform.set_quaternion(source.transform.get_quaternion());
        target.transform.set_scale(source.transform.get_scale());
    }

    // Commands may queue further commands; the drain repeats until quiet. A
    // command that keeps re-queueing itself would never let a frame end, so
    // the drain gives up after this many rounds and leaves the remainder for
    // the next drain.
    constexpr int k_max_drain_rounds = 32;

    // Stamps the walks, unique across every scene in the process so a node
    // that moves between scenes can never carry a mark that happens to match
    // its new scene's latest walk. Main-thread-only, like the walks.
    uint64_t g_update_stamp = 0;

    /**
     * @brief Storage for every scene-owned node in the process: fixed-size
     *        pages that never move, so a node keeps its address for its whole
     *        life whichever scene owns it.
     *
     * One pool for all scenes, so ownership can move from one scene to
     * another without moving the node. Beside each node it keeps whether
     * the slot is live and the node's place in its owning scene's owned
     * list. Freed slots are recycled; the pages are kept for the life of the
     * process. Under AddressSanitizer a free slot is poisoned, so a command
     * that still names a freed node is reported as a use after free.
     * Main-thread-only, like the scenes.
     */
    struct node_pool
    {
        node_pool() = default;
        node_pool(const node_pool&) = delete;
        node_pool& operator=(const node_pool&) = delete;
        node_pool(node_pool&&) = delete;
        node_pool& operator=(node_pool&&) = delete;
        ~node_pool()
        {
            // The pages destroy their slots as they go; every one is free
            // by now.
            for (const std::unique_ptr<page>& p : m_pages)
            {
                for (std::optional<runtime::node>& slot : p->slots)
                {
                    unpoison_slot(&slot, sizeof(slot));
                }
            }
        }

        // Constructs a node in a free slot and reports the slot.
        runtime::node& allocate(uint32_t& slot)
        {
            if (m_free.empty())
            {
                const std::size_t base = m_pages.size() * k_page_size;
                m_pages.push_back(std::make_unique<page>());
                // Pushed in reverse so the new page hands out its lowest slot first.
                for (std::size_t i = k_page_size; i-- > 0;)
                {
                    m_free.push_back(static_cast<uint32_t>(base + i));
                }
            }

            const uint32_t index = m_free.back();
            std::optional<runtime::node>& target = cell(index);
            unpoison_slot(&target, sizeof(target));
            target.emplace();
            is_live(index) = true;
            // Pop only once the node is in place, so a throwing constructor
            // leaves the slot on the free list.
            m_free.pop_back();
            slot = index;
            return *target;
        }

        // Destroys the node in @p slot and frees the slot.
        void release(uint32_t slot)
        {
            if (!is_live(slot))
            {
                return;
            }
            std::optional<runtime::node>& target = cell(slot);
            target.reset();
            is_live(slot) = false;
            poison_slot(&target, sizeof(target));
            m_free.push_back(slot);
        }

        // The place of the node in @p slot in its owning scene's owned list.
        uint32_t& owned_index(uint32_t slot) const noexcept
        {
            return m_pages[slot / k_page_size]->owned_index[slot % k_page_size];
        }

    private:
        static constexpr std::size_t k_page_size = 64;

        struct page
        {
            page()
            {
                for (std::optional<runtime::node>& slot : slots)
                {
                    poison_slot(&slot, sizeof(slot));
                }
            }

            std::array<std::optional<runtime::node>, k_page_size> slots;
            std::array<bool, k_page_size> live{};
            std::array<uint32_t, k_page_size> owned_index{};
        };

        bool& is_live(uint32_t slot) const noexcept
        {
            return m_pages[slot / k_page_size]->live[slot % k_page_size];
        }

        std::optional<runtime::node>& cell(uint32_t slot) const noexcept
        {
            return m_pages[slot / k_page_size]->slots[slot % k_page_size];
        }

        std::vector<std::unique_ptr<page>> m_pages;
        std::vector<uint32_t> m_free;
    };

    node_pool& nodes()
    {
        static node_pool pool;
        return pool;
    }
} // namespace

runtime::scene::traversal_scope::traversal_scope(scene* scene) noexcept : m_scene{scene}
{
    if (m_scene != nullptr)
    {
        ++m_scene->m_traversal_depth;
    }
}

runtime::scene::traversal_scope::~traversal_scope()
{
    if (m_scene != nullptr)
    {
        --m_scene->m_traversal_depth;
    }
}

runtime::scene::scene()
{
    // Wire the root to the scene's component store so every node added under it
    // inherits the store (via node::add) and can carry components, and point
    // the store back here so nodes can reach the deferred command queue.
    components.m_scene = this;
    root.set_store(&components);
}

runtime::scene::~scene()
{
    if (!m_pending.empty())
    {
        // Applying them now would touch nodes whose owners may already be
        // tearing down; dropping is the safe choice, but it is worth a note.
        LOG_WRN("runtime::scene: destroyed with %zu deferred command(s) never applied", m_pending.size());
        m_pending.clear();
    }

    // Normally quit() has already emptied the scene and this is a no-op.
    release_all();
}

void runtime::scene::init()
{
    LOG_INF("Init Scene Graph");
    // The root node is always present; subtrees parent under it via node::add.
    // Node add/remove and traversal diagnostics are expected to be logged from
    // scene API calls.
}

void runtime::scene::quit()
{
    LOG_INF("Quit Scene Graph");
    // Apply what was asked for, then free everything while the subsystems the
    // components unwind against (renderer registries, lights, cameras, GPU
    // buffers) are still up.
    apply_deferred();
    release_all();
}

void runtime::scene::fixed_update()
{
    // With no type that has the hook there is nothing to dispatch, and the
    // walk waits for whoever needs it next.
    if (!components.has_fixed_update_hooks())
    {
        return;
    }
    // on_fixed_update hooks may not restructure the lists walked here; the
    // scope makes the immediate APIs assert (debug) or defer (release). What
    // they queue waits for apply_deferred, after the fixed step.
    traversal_scope traversal{this};
    const uint64_t stamp = current_walk();
    components.fixed_update_visited(stamp, ++g_update_stamp);
}

void runtime::scene::update()
{
    if (!components.has_update_hooks())
    {
        return;
    }
    // As fixed_update: the hooks' structural changes wait for apply_deferred.
    traversal_scope traversal{this};
    const uint64_t stamp = current_walk();

    // on_update runs one component type at a time, each a pass over that
    // type's pool, to the components whose owner the walk stamped, in walk
    // order. Components bridge to shared subsystems (renderer registries, the
    // light list, per-draw GPU buffers), none of which are thread-safe, so
    // this stays on the main thread too.
    components.update_visited(stamp, ++g_update_stamp);
}

void runtime::scene::propagate_transforms()
{
    traversal_scope traversal{this};
    const uint64_t stamp = current_walk();

    // Nothing moved or re-linked anywhere since the latest pass over this
    // same walk: every matrix it settled still stands.
    const uint64_t epoch = node::change_epoch();
    if (epoch == m_settled_epoch && stamp == m_settled_walk)
    {
        return;
    }

    // Parents come before their children in the walk, so each node finds
    // its parent already settled and checks one level: a node recomputes
    // when its own pose changed or its parent took a new matrix, which
    // carries a move down the subtree below it and no further.
    for (const node* target : m_walk_nodes)
    {
        target->settle_world();
    }
    m_settled_epoch = epoch;
    m_settled_walk = stamp;
}

uint64_t runtime::scene::current_walk()
{
    // Which nodes the walk reaches, and in which order, depends only on the
    // links and the active flags, so a walk stands until one of them changes
    // somewhere.
    // A node is unlinked, which moves the structure version, before it can
    // be retired and freed, so m_walk_nodes, which is read only after this
    // check, never names a freed node: a list taken before a retirement is
    // rebuilt here without being read.
    const uint64_t structure = node::structure_version();
    if (m_walk_stamp == 0 || structure != m_walked_structure)
    {
        walk();
        m_walked_structure = structure;
    }
    return m_walk_stamp;
}

void runtime::scene::walk()
{
    // One serial depth-first walk lists the nodes it reaches (effectively
    // active, linked under the root), parents before children, and stamps
    // each with its place in the walk.
    const uint64_t stamp = ++g_update_stamp;
    m_walk_nodes.clear();
    visit(root, stamp);
    m_walk_stamp = stamp;
}

void runtime::scene::visit(node& target, uint64_t stamp)
{
    // A disabled node — or one under a disabled ancestor — freezes its whole
    // subtree: it is not stamped, so none of its components update.
    if (!target.m_effective_active)
    {
        return;
    }
    target.m_visit.stamp = stamp;
    target.m_visit.order = static_cast<uint32_t>(m_walk_nodes.size());
    m_walk_nodes.push_back(&target);
    for (node* child : target.children())
    {
        visit(*child, stamp);
    }
}

runtime::node& runtime::scene::create_node(core::string_id name, node* parent)
{
    uint32_t slot = 0;
    node& created = nodes().allocate(slot);
    created.m_pool_slot = slot;
    adopt(created);
    created.m_name = name;
    // Scoped here straight away (which also indexes the name), so the node
    // reaches this scene's queue and find() even before it is linked.
    created.set_store(&components);

    node& target = parent != nullptr ? *parent : root;
    scene* target_scene = target.scene();
    if (target_scene != nullptr && target_scene->is_traversing())
    {
        // The parent's child list may be under a walk right now; link at the
        // next drain, once the walk has unwound.
        target_scene->defer([&target, &created] { target.add(created); });
    }
    else
    {
        target.add(created);
    }
    return created;
}

void runtime::scene::destroy_node(node& target)
{
    if (&target == &root)
    {
        LOG_ERR("runtime::scene::destroy_node: the scene root cannot be destroyed");
        return;
    }
    if (target.m_owning_scene == nullptr)
    {
        // Caller-owned: unlink it and free its components; the memory stays
        // with the caller.
        defer_destroy(target);
        return;
    }
    if (target.m_owning_scene != this)
    {
        target.m_owning_scene->destroy_node(target);
        return;
    }
    if (target.m_destroy_pending)
    {
        LOG_WRN("runtime::scene::destroy_node: '%s' is already pending destruction; ignoring", target.m_name.c_str());
        return;
    }
    target.m_destroy_pending = true;

    defer(
        [this, &target]
        {
            unlink_and_strip(target);
            // The memory goes back once the whole drain is over: a later
            // command in it may still name one of these nodes.
            collect_doomed(target);
        });
}

void runtime::scene::unlink_and_strip(node& target)
{
    // Unlink first so nothing walks into the subtree once it is gone from the
    // scene, then unwind the components (renderer registrations, lights,
    // cameras) of the whole subtree.
    if (node* parent = target.parent())
    {
        parent->remove(target);
    }
    release_subtree_components(target);
}

void runtime::scene::collect_doomed(node& target)
{
    for (node* child : target.children())
    {
        // A descendant with a destroy request of its own (queued, or already
        // collected) is left to it.
        if (!child->m_destroy_pending)
        {
            collect_doomed(*child);
        }
    }
    // Children first, so each is freed while its parent is still there to
    // detach from. A caller-owned node is not ours to free; its parent's
    // destruction orphans it. A scene-owned node goes to the list of the
    // scene that owns it, normally this one.
    if (target.m_owning_scene != nullptr)
    {
        target.m_destroy_pending = true;
        target.m_owning_scene->m_doomed.push_back(target.handle());
    }
}

void runtime::scene::free_doomed()
{
    std::vector<node_handle> doomed;
    doomed.swap(m_doomed);
    for (const node_handle& handle : doomed)
    {
        // Gone already when the scene that owned it by then has freed it
        // (its own drain, or its teardown). Its owner may have changed since
        // it was retired; the scene that owns it now frees it.
        if (node* target = handle.get(); target != nullptr && target->m_owning_scene != nullptr)
        {
            target->m_owning_scene->free_node(*target);
        }
    }
}

void runtime::scene::adopt(node& target)
{
    target.m_owning_scene = this;
    nodes().owned_index(target.m_pool_slot) = static_cast<uint32_t>(m_owned.size());
    m_owned.push_back(&target);
}

void runtime::scene::disown(node& target)
{
    // Swap-and-pop, keeping the moved node's recorded place in step.
    const uint32_t index = nodes().owned_index(target.m_pool_slot);
    node* last = m_owned.back();
    m_owned[index] = last;
    nodes().owned_index(last->m_pool_slot) = index;
    m_owned.pop_back();
    target.m_owning_scene = nullptr;
}

void runtime::scene::take_ownership(node& target)
{
    if (target.m_owning_scene == this || target.m_owning_scene == nullptr)
    {
        return;
    }
    target.m_owning_scene->disown(target);
    adopt(target);
}

void runtime::scene::free_node(node& target)
{
    disown(target);
    nodes().release(target.m_pool_slot);
}

runtime::node& runtime::scene::clone(node& source, node* parent)
{
    node& copy = create_node(source.m_name, parent);
    copy_pose(source, copy);

    // The copy's components go into the store it is scoped to right now; if
    // that scene is mid-walk its pools must not grow, so the rest waits for
    // its next drain.
    scene* copy_scene = copy.scene();
    if (copy_scene != nullptr && copy_scene->is_traversing())
    {
        copy_scene->defer([this, &source, &copy] { clone_contents(source, copy); });
    }
    else
    {
        clone_contents(source, copy);
    }
    return copy;
}

void runtime::scene::clone_contents(node& source, node& copy)
{
    // Plan the whole subtree before creating anything. The copy may sit
    // inside the source subtree (a node cloned under its own child), and the
    // plan must not walk into the nodes it is about to make.
    struct planned
    {
        node* source;
        std::size_t parent;
    };
    std::vector<planned> plan{planned{&source, 0}};
    for (std::size_t i = 0; i < plan.size(); ++i)
    {
        for (node* child : plan[i].source->children())
        {
            // A transient subtree is built again by what the copy carries; it is not copied.
            if (child != &copy && !child->is_transient())
            {
                plan.push_back(planned{child, i});
            }
        }
    }

    // Breadth-first, so every parent copy exists before its children and
    // siblings keep their order.
    std::vector<node*> copies(plan.size(), nullptr);
    for (std::size_t i = 0; i < plan.size(); ++i)
    {
        node& from = *plan[i].source;
        node* to = &copy;
        if (i != 0)
        {
            to = &create_node(from.m_name, copies[plan[i].parent]);
            copy_pose(from, *to);
        }
        copies[i] = to;
        to->copy_components_from(from);
        // After the components, so a disabled copy hides them through the
        // usual on_active_changed.
        to->set_active(from.m_active);
    }
}

std::size_t runtime::scene::node_count() const noexcept
{
    return m_owned.size();
}

runtime::node* runtime::scene::find(core::string_id name)
{
    if (name.empty())
    {
        return nullptr;
    }
    auto it = m_name_index.find(name);
    return it != m_name_index.end() ? it->second.first : nullptr;
}

void runtime::scene::index_name(node& target)
{
    if (target.m_name.empty())
    {
        return;
    }
    // Appended at the tail, so the head is the node that has held the name
    // longest.
    name_chain& chain = m_name_index[target.m_name];
    target.m_name_prev = chain.last;
    target.m_name_next = nullptr;
    if (chain.last != nullptr)
    {
        chain.last->m_name_next = &target;
    }
    else
    {
        chain.first = &target;
    }
    chain.last = &target;
}

void runtime::scene::unindex_name(node& target)
{
    if (target.m_name.empty())
    {
        return;
    }
    auto it = m_name_index.find(target.m_name);
    if (it == m_name_index.end())
    {
        return;
    }
    name_chain& chain = it->second;
    // Unlinked in O(1), however many nodes share the name. A node with no
    // predecessor that is not the head is not in this chain.
    if (target.m_name_prev == nullptr && chain.first != &target)
    {
        return;
    }
    (target.m_name_prev != nullptr ? target.m_name_prev->m_name_next : chain.first) = target.m_name_next;
    (target.m_name_next != nullptr ? target.m_name_next->m_name_prev : chain.last) = target.m_name_prev;
    target.m_name_prev = nullptr;
    target.m_name_next = nullptr;
    if (chain.first == nullptr)
    {
        m_name_index.erase(it);
    }
}

void runtime::scene::release_all()
{
    // A node retired here whose ownership has moved to another scene since
    // is that scene's to free, at its next drain.
    for (const node_handle& handle : m_doomed)
    {
        if (node* target = handle.get();
            target != nullptr && target->m_owning_scene != nullptr && target->m_owning_scene != this)
        {
            target->m_owning_scene->m_doomed.push_back(handle);
        }
    }
    m_doomed.clear();

    // Everything the scene can reach: the tree under the root, then each
    // scene-owned node outside it (detached, or re-parented into another
    // scene) with its subtree. Each subtree is listed in pre-order, so
    // walking the list backwards mostly meets a node after its descendants;
    // where it does not, freeing the parent first only orphans them.
    std::vector<node*> order;
    std::unordered_set<const node*> seen;
    std::vector<node*> stack;
    auto gather = [&](node& top)
    {
        stack.push_back(&top);
        while (!stack.empty())
        {
            node* current = stack.back();
            stack.pop_back();
            if (!seen.insert(current).second)
            {
                continue;
            }
            order.push_back(current);
            const std::vector<node*>& children = current->children();
            for (auto it = children.rbegin(); it != children.rend(); ++it)
            {
                stack.push_back(*it);
            }
        }
    };
    gather(root);
    for (node* owned : m_owned)
    {
        gather(*owned);
    }

    std::size_t cut_loose = 0;
    for (auto it = order.rbegin(); it != order.rend(); ++it)
    {
        node& target = **it;
        if (&target == &root)
        {
            continue;
        }
        if (target.m_owning_scene == this)
        {
            // Frees its components (on_destroy) and detaches it; anything
            // still below it has already been freed or cut loose.
            free_node(target);
            continue;
        }
        if (target.m_store != &components)
        {
            continue;
        }

        // Not ours to free (caller-owned, or another scene's node linked in
        // here): free its components while the store is alive and drop the
        // store, so destroying it later never reaches into this scene. The
        // links below it stay intact for its owner.
        target.release_components();
        unindex_name(target);
        target.m_store = nullptr;
        if (target.m_parent == &root)
        {
            ++cut_loose;
            root.remove(target);
        }
    }

    if (cut_loose > 0)
    {
        LOG_WRN("runtime::scene: %zu caller-owned subtree(s) still attached at teardown; freed their components",
                cut_loose);
    }
}

void runtime::scene::defer(std::function<void()> command)
{
    if (!command)
    {
        return;
    }
    m_pending.push_back(std::move(command));
}

void runtime::scene::defer_destroy(node& target, std::function<void()> release)
{
    if (target.m_destroy_pending)
    {
        LOG_WRN("runtime::scene::defer_destroy: '%s' is already pending destruction; ignoring", target.m_name.c_str());
        return;
    }
    target.m_destroy_pending = true;

    defer(
        [this, &target, release = std::move(release)]
        {
            unlink_and_strip(target);
            target.m_destroy_pending = false;

            // Hand the memory back to the owner last. The node must not be
            // touched after this: the owner is free to delete it here.
            if (release)
            {
                release();
            }
        });
}

void runtime::scene::defer_reparent(node& target, node* new_parent)
{
    defer(
        [&target, new_parent]
        {
            if (new_parent != nullptr)
            {
                new_parent->add(target);
            }
            else if (node* parent = target.parent())
            {
                parent->remove(target);
            }
        });
}

void runtime::scene::defer_set_active(node& target, bool active)
{
    defer([&target, active] { target.set_active(active); });
}

void runtime::scene::apply_deferred()
{
    if (drain_commands())
    {
        free_doomed();
    }
}

bool runtime::scene::drain_commands()
{
    if (is_traversing())
    {
        LOG_ERR("runtime::scene::apply_deferred: called during a traversal; commands stay queued");
        return false;
    }

    for (int round = 0; round < k_max_drain_rounds && !m_pending.empty(); ++round)
    {
        // Swap the batch out so commands queued while it runs land in a fresh
        // queue for the next round rather than invalidating this walk.
        std::vector<std::function<void()>> batch;
        batch.swap(m_pending);
        for (std::function<void()>& command : batch)
        {
            command();
        }
    }

    if (!m_pending.empty())
    {
        // The retired nodes stay allocated (detached, component-less) until a
        // drain completes: a command left over may still name one.
        LOG_ERR("runtime::scene::apply_deferred: commands kept re-queueing for %d rounds; %zu left for the next drain",
                k_max_drain_rounds,
                m_pending.size());
        return false;
    }
    return true;
}

std::size_t runtime::scene::pending_command_count() const noexcept
{
    return m_pending.size();
}

bool runtime::scene::is_traversing() const noexcept
{
    return m_traversal_depth > 0;
}
