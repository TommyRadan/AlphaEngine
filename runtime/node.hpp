// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file node.hpp
 * @brief Scene-graph node — the entity in the entity/component model.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

#include <core/export.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/math/transform.hpp>
#include <core/string_id.hpp>
#include <runtime/component.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct scene;

    /**
     * @brief A node in the scene hierarchy — the entity of the
     *        entity/component model.
     *
     * Every node has two intrinsic things: a local @ref transform (its pose
     * relative to its parent) and a set of parent/child links, so world
     * matrices propagate down the tree the way @c GameObject
     * hierarchies do. Everything else a node "is" — a mesh, a
     * camera, a light, an audio emitter — is expressed by attaching
     * **components**. A node carrying no components is an empty group used to
     * move a subtree as a unit.
     *
     * Components are not stored in the node. The node records, per component,
     * a @ref component_handle into a pool owned by the scene's
     * @ref component_store (set via @ref set_store, normally inherited from the
     * parent on @ref add). The node owns the *handle* and drives the
     * component's lifetime — destroying the node, or calling
     * @ref remove_component, frees the pooled storage — while the store (the
     * subsystem) owns the *data*. This keeps component data contiguous in its
     * subsystem and lets nodes stay small. The handles are indexed by
     * @ref component_type_id, so @ref get_component and @ref has_component
     * are an array lookup, however many components the node carries.
     *
     * **Ownership.** Nodes are normally owned by a scene: create them with
     * @c scene::create_node, retire them with @c scene::destroy_node, and
     * the scene keeps each one at a stable address until then (and frees
     * whatever is left when it quits). A node can still be constructed
     * directly — a stack node in a test, an embedded root — in which case
     * the caller owns it and must keep it alive while it is wired into a
     * tree. Links are non-owning raw pointers either way: a node never
     * deletes its parent or children. The destructor detaches from the
     * parent, orphans children back to world space, and frees this node's
     * components. Main-thread-only.
     *
     * **Structural mutation during a traversal.** While the scene is walking
     * the tree — inside a component's @c on_fixed_update or @c on_update
     * (from the scene's walks or @ref update_subtree) or
     * @c on_active_changed (from @ref set_active) — the node, child and
     * component lists being iterated must not change.
     * The immediate APIs (@ref add, @ref remove, @ref set_active,
     * @ref remove_component, @ref remove_all_components, and
     * @ref add_component when it would replace a component the node already
     * has) detect that case through the owning @ref runtime::scene: in debug
     * builds they assert; in release builds they log an error and apply the
     * call at the scene's next @ref runtime::scene::apply_deferred instead. Code that
     * needs to mutate the tree from a hook should say so explicitly with the
     * scene's @c destroy_node / @c defer_remove_component / @c defer_reparent
     * / @c defer_set_active, reached via @ref scene.
     *
     * **Adding components during a traversal** is legal: component storage
     * never moves, so a hook can create a node (@c scene::create_node) and
     * give it components and a behaviour in the same call, or give a new
     * component to an existing node. A component added during a walk first
     * runs its @c on_fixed_update / @c on_update on the next walk.
     */
    struct ALPHA_API node
    {
        node();
        ~node();

        // Non-copyable: a node holds raw parent/child links and component
        // handles that a copy would alias. Moving would invalidate the
        // addresses children parent against.
        node(const node&) = delete;
        node& operator=(const node&) = delete;
        node(node&&) = delete;
        node& operator=(node&&) = delete;

        /**
         * @brief Local transform, relative to the parent node (or world space
         *        when this node is a root).
         *
         * The transform holds the local pose only; the node composes it with
         * its ancestors' into @ref world_matrix.
         */
        core::transform transform;

        /** @brief Optional label, used by @ref find. Not required to be unique. */
        const core::string_id& name() const noexcept;

        /**
         * @brief Renames the node, keeping its scene's name index (see
         *        @c scene::find) in step.
         */
        void set_name(core::string_id name);

        /**
         * @brief Returns the first node in this subtree (this node included)
         *        whose @ref name equals @p target, or @c nullptr.
         *
         * Depth-first, in child insertion order; each step is an integer
         * compare of interned ids. For a scene-wide lookup by name without the
         * walk, use @c scene::find.
         */
        node* find(core::string_id target);

        /** @brief This node's world-space position (translation of @ref world_matrix), in doubles. */
        core::math::dvec3 world_position() const;

        /**
         * @brief Places the node at @p world_position in world space by solving
         *        for the local position under the current parent.
         */
        void set_world_position(const core::math::dvec3& world_position);

        /**
         * @brief Orients the node so its forward (+X) axis points at @p target
         *        in world space, with @p up (the engine's +Z by default) as the
         *        reference up. Exact when ancestors are unrotated/unscaled;
         *        under a rotated parent the @p up handling is approximate.
         */
        void look_at(const core::math::dvec3& target, const core::math::vec3& up = core::math::world_up);

        /** @brief This node's own active flag (ignores ancestors). */
        bool is_active() const noexcept;

        /** @brief True when this node and every ancestor are active. */
        bool is_effective_active() const noexcept;

        /**
         * @brief Enables or disables this node (and, by inheritance, its subtree).
         *
         * A disabled subtree is skipped by @ref update_subtree and its components
         * are told to hide via @c on_active_changed (a @c mesh_component,
         * @c renderable_component or @c ui_element_component destroys its
         * proxy, a @c light_component takes its light out of the enabled
         * lights, a @c camera_component disables its camera), so it stops
         * both updating and drawing. Re-enabling restores it, provided every
         * ancestor is active. Detaching a node from a disabled parent (via
         * @ref remove or the parent's destruction) likewise restores it: a root
         * is effectively active whenever its own flag is.
         *
         * Not callable during a traversal — see the class notes.
         */
        void set_active(bool active);

        /**
         * @brief Attaches @p child below this node.
         *
         * Re-parents @p child (detaching it from any previous parent first),
         * points its transform at this node so world matrices propagate, and
         * hands it this node's store: a child with no store simply adopts it,
         * while a child already scoped to a *different* store has its subtree's
         * components migrated into this one (see @ref set_store). A parent
         * without a store leaves the child's store untouched.
         *
         * Rejected, with an error logged and no change made, when @p child is
         * this node or one of its ancestors — that would close a cycle.
         *
         * Not callable during a traversal — see the class notes.
         */
        void add(node& child);

        /**
         * @brief Attaches @p child below this node as its child number
         *        @p index: @ref add, then a move among the children so that
         *        @p child stands at @p index (or last, past the end).
         *
         * Also reorders a node that is already a child. The order of the
         * children is the order the walk visits them in, and the order a
         * scene file lists them in.
         *
         * Not callable during a traversal — see the class notes.
         */
        void insert(node& child, std::size_t index);

        /**
         * @brief Detaches @p child, returning it to world space. No-op if not a child.
         *
         * The detached child becomes a root, so its effective-active state
         * reverts to its own flag (components hidden only because an ancestor
         * was disabled are shown again).
         *
         * Not callable during a traversal — see the class notes.
         */
        void remove(node& child);

        /** @brief Parent node, or @c nullptr when this node is a root. */
        node* parent() const noexcept;

        /** @brief This node's place among its parent's @ref children; 0 for a root. */
        std::size_t sibling_index() const noexcept;

        /**
         * @brief Direct children, in insertion order.
         *
         * Detaching a child leaves a hole in the list rather than shifting
         * its later siblings, so it costs O(1) however many children the
         * node has; the holes are closed here, in one pass, before the list
         * is handed out, so the list returned never holds a null.
         */
        const std::vector<node*>& children() const noexcept;

        /**
         * @brief Updates this node's components, then recurses into children.
         *
         * Calls each component's @c on_update(node&) (those that define one),
         * node by node, depth-first, and on each node by the types' declared
         * update order (@ref update_order_of). Skipped entirely — this node and its
         * subtree — unless the node is effectively active. The scene's own
         * per-frame @ref runtime::scene::update does not come through here
         * (it dispatches each component type's pool as a unit); this is for
         * driving a subtree by hand, e.g. one that is not linked under a
         * scene root.
         */
        void update_subtree();

        /**
         * @brief World-space matrix of this node: @c parent.world_matrix() *
         *        local when parented, otherwise the local matrix.
         *
         * Cached, and recomputed only when this node's local pose, its parent
         * or its parent's world matrix changed. Checking costs O(1) while no
         * transform anywhere has changed and no node has been re-linked
         * since this node was last read or settled (the scene's
         * @c transform_propagation pass settles every node it walks, parents
         * first, so the reads after it are O(1)); otherwise the check climbs
         * to the first ancestor already checked since the latest change.
         *
         * Composed in doubles, so a node far from the origin keeps its
         * place; code that draws it narrows the matrix relative to an origin
         * near the camera (@c core::math::relative_to).
         */
        core::math::dmat4 world_matrix() const;

        /**
         * @brief A stamp of @ref world_matrix: settles it as
         *        @ref world_matrix does and returns the stamp it was computed
         *        under, which changes exactly when the matrix is recomputed.
         *
         * Stamps come from one process-wide counter, so a stamp names one
         * computed matrix, and a caller may key data derived from the matrix
         * (a render proxy's pose, the per-draw block) on the stamp alone.
         */
        uint64_t world_version() const;

        /**
         * @brief Sets the component store this node — and its whole subtree —
         *        draws its component pools from.
         *
         * Usually called indirectly: a scene's root is given the store by
         * @ref runtime::scene, and @ref add hands it down the tree. A node
         * that already carries components has them migrated into the new
         * store (moved, so no @c on_destroy / @c on_attach fires and every
         * external registration survives). Passing @c nullptr unscopes the
         * subtree; components cannot exist without a pool, so any it carries
         * are freed (with @c on_destroy) first.
         */
        void set_store(component_store* store);

        /** @brief Component store backing this node, or @c nullptr if unscoped. */
        component_store* store() const noexcept;

        /**
         * @brief The scene this node belongs to, or @c nullptr when its store
         *        is not owned by a @ref runtime::scene (or it has none).
         *
         * This is how a component reaches the scene's deferred command queue
         * from inside a hook: @c owner.scene()->destroy_node(owner).
         */
        runtime::scene* scene() const noexcept;

        /**
         * @brief The scene whose node pool holds this node's memory, or
         *        @c nullptr for a caller-owned node.
         *
         * Set by @c scene::create_node. It stays the creating scene even if
         * the node is later re-parented into another scene's tree (that
         * changes @ref scene, not the owner); @c scene::destroy_node routes
         * to it.
         */
        runtime::scene* owning_scene() const noexcept;

        /**
         * @brief True between a @c scene::destroy_node / @c defer_destroy
         *        request for this node and the @c scene::apply_deferred that
         *        applies it.
         *
         * Lets a component's @c on_update skip work on a node that is already
         * on its way out.
         */
        bool is_destroy_pending() const noexcept;

        /**
         * @brief A generational weak reference to this node, for code that
         *        keeps the node across frames without owning it.
         *
         * Every call returns the same handle; it reads as empty once the node
         * has been destroyed, even if a later node reuses its slot or its
         * address (see @ref node_handle).
         */
        node_handle handle() const noexcept;

        /**
         * @brief The GUID of the object file this node is saved to as a
         *        top-level node of a scene in the split form
         *        (runtime/scene_serializer.hpp), or nil until a split save
         *        gives it one or a load gives it back.
         *
         * Kept with the node across saves and loads, so its file keeps its
         * name; @c scene::clone does not copy it, so a duplicate is saved to
         * a file of its own.
         */
        const core::guid& object_id() const noexcept
        {
            return m_object_id;
        }

        /** @brief Sets @ref object_id; the scene serializer's to call. */
        void set_object_id(const core::guid& id) noexcept
        {
            m_object_id = id;
        }

        /**
         * @brief Where a split save placed this node among its siblings (its
         *        object file's @c "order"), or NaN before one did.
         */
        double object_order() const noexcept
        {
            return m_object_order;
        }

        /** @brief Sets @ref object_order; the scene serializer's to call. */
        void set_object_order(double order) noexcept
        {
            m_object_order = order;
        }

        /**
         * @brief Whether the node and its subtree are made by code at run
         *        time from something else in the scene (a world panel's
         *        widgets), which builds them again: a scene file, a prefab or
         *        a save game does not save them, and @c scene::clone does not
         *        copy them.
         */
        bool is_transient() const noexcept
        {
            return m_transient;
        }

        /** @brief Sets @ref is_transient. */
        void set_transient(bool transient) noexcept
        {
            m_transient = transient;
        }

        /**
         * @brief Adds (or replaces) the @c C component on this node.
         *
         * Stores @p value in the scene's pool for @c C and records its handle,
         * then dispatches @c on_attach. Returns a pointer to the pooled
         * component, which stays valid until the component is removed, or
         * @c nullptr if the node has no store yet.
         *
         * Callable from inside a traversal (a hook): the component is attached
         * at once and first updated on the next walk. Replacing an existing
         * @c C is the exception, since the component being replaced may be
         * the one whose hook is running: from inside a traversal that asserts
         * in debug builds, and in release builds returns @c nullptr and
         * applies the replacement at the scene's next
         * @c scene::apply_deferred.
         */
        template<typename C>
        C* add_component(C value)
        {
            if (m_store == nullptr)
            {
                LOG_WRN("runtime::node::add_component: node has no component store");
                return nullptr;
            }

            if (has_component<C>() && reject_during_traversal("add_component (replacing a component)"))
            {
                // Release builds apply the add once the traversal has unwound.
                // The value is boxed so the command stays copyable (as
                // std::function requires) even for move-only components.
                auto boxed = std::make_shared<C>(std::move(value));
                defer([this, boxed] { add_component<C>(std::move(*boxed)); });
                return nullptr;
            }

            remove_component<C>();
            const uint32_t type = component_type_id<C>();
            component_handle handle =
                m_store->insert<C>(std::move(value), component_store::owner_record{this, &m_visit});
            record_component(type, handle);

            C* component = m_store->get<C>(handle);
            // Components that bridge to a subsystem (e.g. creating a render
            // proxy) wire themselves up here, now that they know their
            // owning node. Plain-data components define no on_attach and skip
            // this. The pooled component may be relocated later, so on_attach
            // must key any external registration off stable state (its owned
            // heap object / the node's transform), not its own address.
            if constexpr (requires(C& c, node& n) { c.on_attach(n); })
            {
                if (component != nullptr)
                {
                    component->on_attach(*this);
                }
            }
            // If the node is currently disabled, hide the freshly attached
            // component so it matches the subtree's visibility.
            if (!m_effective_active)
            {
                m_store->set_active(type, handle, *this, false);
            }
            return component;
        }

        /** @brief Pointer to this node's @c C component, or @c nullptr if it has none. */
        template<typename C>
        C* get_component() noexcept
        {
            if (m_store == nullptr)
            {
                return nullptr;
            }
            const component_handle handle = component_handle_of(component_type_id<C>());
            return handle.valid() ? m_store->get<C>(handle) : nullptr;
        }

        /** @brief True when this node carries a @c C component. */
        template<typename C>
        bool has_component() const noexcept
        {
            return component_handle_of(component_type_id<C>()).valid();
        }

        /**
         * @brief Removes this node's @c C component and frees its pooled
         *        storage (dispatching @c on_destroy). No-op if absent.
         *
         * Not callable during a traversal — see the class notes.
         */
        template<typename C>
        void remove_component()
        {
            if (!has_component<C>())
            {
                return;
            }
            if (reject_during_traversal("remove_component"))
            {
                defer([this] { remove_component<C>(); });
                return;
            }

            const uint32_t type = component_type_id<C>();
            const component_handle handle = component_handle_of(type);
            if (m_store != nullptr)
            {
                m_store->remove<C>(handle);
            }
            forget_component(type);
        }

        /**
         * @brief Removes this node's component of type @p type (a
         *        @ref component_type_id) and frees its pooled storage
         *        (dispatching @c on_destroy), as @ref remove_component<C>
         *        does, for code that holds a component's type by id alone:
         *        one whose type it cannot name. No-op if absent.
         *
         * Not callable during a traversal — see the class notes.
         */
        void remove_component(uint32_t type);

        /**
         * @brief Removes every component on this node, freeing their pooled
         *        storage (dispatching @c on_destroy on each). Children are
         *        untouched.
         *
         * Not callable during a traversal — see the class notes.
         */
        void remove_all_components();

        /**
         * @brief The type of every component on this node, in the order they
         *        were added (a replaced component counts as added last).
         *
         * For code that walks a node's components without naming their
         * types, such as the scene serializer, which maps each one to its
         * registered name (runtime/reflection.hpp).
         */
        std::vector<std::type_index> component_types() const;

        /**
         * @brief The @ref component_type_id of every component on this node,
         *        in the order of @ref component_types.
         */
        std::vector<uint32_t> component_type_ids() const
        {
            return m_component_order;
        }

    private:
        // The scene applies deferred commands against these and owns the
        // pool slot, name and visit bookkeeping.
        friend struct scene;

        // The handle of this node's component of type @p type (a
        // component_type_id), or an invalid one when it has none.
        component_handle component_handle_of(uint32_t type) const noexcept
        {
            return type < m_component_index.size() ? m_component_index[type] : component_handle{};
        }

        // Records / drops the component of type @p type in both the index
        // and the order list.
        void record_component(uint32_t type, component_handle handle);
        void forget_component(uint32_t type);

        // Recomputes effective-active from @p parent_effective, dispatching
        // on_active_changed to this node's components when it flips, and recurses
        // into children with the new value.
        void refresh_active(bool parent_effective);

        // Frees this node's components without any traversal check; shared by
        // the destructor, remove_all_components and set_store(nullptr).
        void release_components();

        // Unlinks this node from its parent (child list and transform) without
        // touching the active state; add and remove decide what follows.
        void detach_from_parent();

        // True when the owning scene is mid-traversal, in which case the
        // named immediate mutation must not run. Logs an error, asserts in
        // debug builds, and in release builds tells the caller to defer.
        bool reject_during_traversal(const char* operation) const;

        // Queues @p command on the owning scene for its next apply_deferred.
        void defer(std::function<void()> command);

        // Gives this (fresh) node a copy of every component on @p source that
        // can be copied, dispatching on_attach as add_component would: a
        // registered type through its reflected fields (type_info::copy), any
        // other through its clone() or copy constructor.
        void copy_components_from(node& source);

        // Moves this node in or out of its scene's name index; called around
        // every change of name or of scene.
        void index_name();
        void unindex_name();

        // Closes the holes detached children left in m_children, keeping
        // the order of the rest, and renumbers their m_sibling_index.
        void compact_children() const noexcept;

        // Brings the world-matrix cache up to date (see world_matrix): the
        // parent's first, then this node's against it.
        void settle_world() const;

        // Forces the next settle_world to recompute, for a change of parent.
        void invalidate_world() noexcept;

        // Moves whenever any local pose or any parent link in the process
        // changes: while it stands still, a world matrix checked at it is
        // still current.
        static uint64_t change_epoch() noexcept;

        // Moves whenever any node in the process changes parent or
        // effective-active state: while it stands still, a scene's walk
        // (which nodes it reaches, and in which order) is still current.
        static uint64_t structure_version() noexcept;

        node* m_parent;
        // Null where a child was detached, until compact_children closes
        // the hole; m_child_holes counts them. Mutable so the const
        // children() can compact before handing the list out.
        mutable std::vector<node*> m_children;
        mutable uint32_t m_child_holes;
        // This node's position in its parent's m_children, so detaching it
        // needs no search.
        uint32_t m_sibling_index;
        // This node's neighbours in its scene's name index: the nodes with
        // the same name, oldest first (see scene::find).
        node* m_name_prev;
        node* m_name_next;
        component_store* m_store;
        // Component type ids in the order the components were added; the
        // handles live in m_component_index, indexed by type id (invalid
        // where the node has no component of that type).
        std::vector<uint32_t> m_component_order;
        std::vector<component_handle> m_component_index;
        core::string_id m_name;

        // Scene-pool ownership (see owning_scene); m_pool_slot is meaningful
        // only while m_owning_scene is set.
        runtime::scene* m_owning_scene;
        uint32_t m_pool_slot;

        // Written by the scene's walks; read by the store's per-type hook
        // dispatches and each_visited through the owner record.
        visit_mark m_visit;

        // This node's slot in the process-wide node registry; see handle.
        node_handle m_handle;

        // World-matrix cache (see world_matrix). m_world_version is the
        // stamp m_world was computed under, 0 when it must be recomputed;
        // the two "seen" stamps are the inputs it was computed from (the
        // parent's stamp is 0 for a root), and m_world_checked the change
        // epoch it was last checked at.
        mutable core::math::dmat4 m_world;
        mutable uint64_t m_world_version;
        mutable uint64_t m_seen_local_version;
        mutable uint64_t m_seen_parent_version;
        mutable uint64_t m_world_checked;

        // The node's identity in a split scene; see object_id and object_order.
        core::guid m_object_id{};
        double m_object_order{std::numeric_limits<double>::quiet_NaN()};

        bool m_active;
        bool m_effective_active;
        bool m_destroy_pending;
        bool m_transient{false};
    };
} // namespace runtime
