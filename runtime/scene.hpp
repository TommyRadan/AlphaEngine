// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene.hpp
 * @brief Scene graph subsystem entry point.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/guid.hpp>
#include <core/string_id.hpp>
#include <runtime/component.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct engine_services;
    struct scene_manager;

    /** @brief An object file of a split scene that is a scene's own (@ref scene::own_files). */
    struct own_object_file
    {
        /** @brief The object the scene loaded from the file, wrote to it or holds back in it. */
        core::guid object;
        /** @brief Which of the scene's saves last wrote it, counted from 1; 0 for one only loaded or copied. */
        std::uint64_t save{0};
    };

    /** @brief The object files of one split scene file that are a scene's own, by file name. */
    using own_object_files = std::map<std::string, own_object_file>;

    /**
     * @brief A scene: owns its nodes, the component store they draw from and
     *        the @ref root of their hierarchy.
     *
     * Owned by @ref runtime::scene_manager (one persistent scene plus whatever
     * is loaded). Brings itself up and down with the same @ref init / @ref quit
     * shape as the other subsystems.
     *
     * **Nodes.** @ref create_node allocates a node in the process-wide node
     * pool — fixed-size pages, so its address is stable for its whole life —
     * names it, links it under a parent (the root by default) and makes this
     * scene its owner. @ref destroy_node retires a node and everything below
     * it at the next deferred-command drain (see Deferred commands below).
     * What the scene still owns when it quits is freed then, while the
     * renderer the components unwind against is still up, so no node
     * outlives the engine. A scene-owned node always belongs to the scene it
     * is linked into: linking it under a node of another scene (@ref node::add,
     * @ref defer_reparent) moves its ownership, and its subtree's, to that
     * scene, so unloading the scene it came from leaves it alone. A node
     * constructed directly (a stack node, a test fixture) can still be
     * linked in; it stays owned by its caller.
     *
     * **Walks.** The scene's walk goes through the tree depth-first and
     * lists every effectively active node linked under the root, parents
     * before children, stamping each with its place in the list. It depends
     * only on the links and the active flags, so it is kept until one of
     * them changes and taken again by the first call that needs it after
     * that. @ref fixed_update runs @c on_fixed_update and @ref update runs
     * @c on_update over it, one component type at a time over that type's
     * pool (see @ref component_store::update_visited): parents before
     * children within a type, types by their declared update order
     * (@ref update_order_of), whatever order they were added in; with no
     * component type that has the hook, either returns at once.
     * @ref each_visited visits one type in the same order;
     * @ref propagate_transforms settles every world matrix in one pass over
     * the list. @ref each and @ref view expose the per-type pools to systems
     * in pool order.
     *
     * **Deferred commands.** While a walk (or @ref each, or a @ref view) is
     * iterating, the node, child and component lists must not change. Any
     * structural change a hook wants — destroy the node it runs on, drop a
     * component, move a node, disable a subtree — is queued with
     * @ref destroy_node, @ref defer_remove_component, @ref defer_reparent or
     * @ref defer_set_active (or the raw @ref defer) and applied, in the order
     * queued, by @ref apply_deferred, which the engine's scheduler calls after
     * every fixed step and after the update (see runtime/scheduler.hpp). A
     * destroyed node is unlinked and loses its components when its command
     * runs, but its memory goes back only once the drain is over — under a
     * @ref scene_manager, once every loaded scene has drained — so a later
     * command that still names it, in this scene's queue or another's,
     * touches a live (if detached) node.
     * Creating a node and adding components need no deferral: a hook can
     * spawn a node with its components and behaviour in one go (see
     * @ref create_node); what it adds first runs on the next walk.
     */
    struct ALPHA_API scene
    {
        /**
         * @brief RAII marker for a traversal in progress.
         *
         * Constructed around every walk that dispatches component hooks or
         * iterates a component pool — @ref update, @ref each, a live
         * @ref view, @ref node::update_subtree and the active-state refresh —
         * so that while any such walk is on the stack @ref is_traversing is
         * true and the node's immediate structural APIs refuse (debug) or
         * defer (release). Nesting is fine; a null scene makes it a no-op.
         */
        struct ALPHA_API traversal_scope
        {
            explicit traversal_scope(scene* scene) noexcept;
            ~traversal_scope();

            traversal_scope(const traversal_scope&) = delete;
            traversal_scope& operator=(const traversal_scope&) = delete;

        private:
            scene* m_scene;
        };

    private:
        // Declared before components and root so they are destroyed after
        // them: the root's destructor orphans its children, whose active-state
        // refresh may still mark a traversal or queue a command here, and
        // every node leaving the scene drops out of the name index.
        int m_traversal_depth{0};
        std::vector<std::function<void()>> m_pending;
        // The nodes sharing one name, as a list threaded through the nodes
        // (node::m_name_prev / m_name_next), oldest first, so a node leaves
        // it in O(1).
        struct name_chain
        {
            node* first{nullptr};
            node* last{nullptr};
        };
        std::unordered_map<core::string_id, name_chain> m_name_index;
        // Nodes this scene owns whose destroy command has run; freed once
        // every queue that could still name one has drained (this scene's,
        // or every scene's under a scene manager). Held as handles: a node
        // whose ownership moved on after it was retired is freed by the
        // scene that owns it by then, and one already freed reads as gone.
        std::vector<node_handle> m_doomed;
        // Every node this scene owns, in no particular order; each one's
        // place here is recorded beside it in the node pool.
        std::vector<node*> m_owned;

    public:
        scene();
        ~scene();

        scene(const scene&) = delete;
        scene& operator=(const scene&) = delete;
        scene(scene&&) = delete;
        scene& operator=(scene&&) = delete;

        /** @brief Initializes the scene graph subsystem. */
        void init();

        /**
         * @brief Shuts the scene down: applies the queued commands, then
         *        frees every node the scene owns.
         *
         * Components are destroyed with their nodes (dispatching
         * @c on_destroy), so their renderer / light / camera registrations
         * unwind here, before the engine takes the renderer down. A
         * caller-owned subtree still linked in is cut loose the way the
         * destructor does it (components freed, store dropped, links below
         * kept). The scene is empty but usable afterwards.
         */
        void quit();

        /**
         * @brief Advances the scene one fixed step: dispatches
         *        @c on_fixed_update per component type, over the walk.
         *
         * Run once per fixed step, through the scene manager, by the engine's
         * @c scripts_fixed stage. Only nodes linked under @ref root and
         * effectively active are updated. The commands the hooks queue wait
         * for @ref apply_deferred.
         */
        void fixed_update();

        /**
         * @brief Advances the scene one frame: dispatches @c on_update per
         *        component type, over the walk.
         *
         * Run once per rendered frame, through the scene manager, by the
         * engine's @c update stage, after the fixed steps and before the
         * renderer draws. Only nodes linked under @ref root and effectively
         * active are updated. The commands the hooks queue wait for
         * @ref apply_deferred.
         */
        void update();

        /**
         * @brief Settles the world matrix of every node the walk reaches, in
         *        one pass over it, parents before children, and dispatches no
         *        hook.
         *
         * Run once per frame by the engine's @c transform_propagation stage,
         * so every pose moved by the update and the animation is settled
         * before the audio and the render extraction read it, each read then
         * O(1). A node recomputes only when its own pose changed or its
         * parent took a new matrix; when no pose or link anywhere has changed
         * since the previous pass, the pass is skipped. A world matrix read
         * at any other time settles itself (@ref node::world_matrix), so the
         * pass changes no result, only when the work is done.
         */
        void propagate_transforms();

        /**
         * @brief Invokes @p fn(node&, C&) on every @c C whose owner the
         *        walk reaches, in walk order: parents before children,
         *        siblings in the order they were added.
         *
         * So an engine system handles one component type the way the
         * per-type hook dispatches do, active nodes under the root only.
         * Marks a traversal while it runs, so structural changes from
         * @p fn defer.
         */
        template<typename C, typename Fn>
        void each_visited(Fn&& fn);

        /**
         * @brief Creates a node owned by this scene, named @p name, under
         *        @p parent (the @ref root when null), and returns it.
         *
         * The node lives at a stable address until @ref destroy_node (or the
         * scene quits). It is scoped to this scene immediately, so it can
         * reach the deferred queue and @ref find sees it, and it takes
         * components and a behaviour at once, even from inside a hook. When
         * @p parent belongs to another scene, the node is that scene's once
         * it is linked (see the class notes). If
         * @p parent's scene is mid-traversal the link itself is deferred to
         * the next @ref apply_deferred, so the node is first walked — and its
         * components first updated — on the walk after that.
         */
        node& create_node(core::string_id name = {}, node* parent = nullptr);

        /**
         * @brief Destroys @p target and its subtree at the next
         *        @ref apply_deferred.
         *
         * When the command runs the node is unlinked from its parent, every
         * component in the subtree is freed (dispatching @c on_destroy), and
         * every scene-owned node in the subtree is freed once the drain is
         * over (under a @ref scene_manager, once every scene has drained).
         * A descendant with its own pending destroy is left to it; a
         * caller-owned descendant is orphaned (it has already lost its
         * components). @p target reports @ref node::is_destroy_pending until
         * it is gone, and a second request for it is ignored. A node owned by
         * another scene is forwarded to that scene; a caller-owned node gets
         * @ref defer_destroy (the scene cannot free its memory). The root
         * cannot be destroyed.
         */
        void destroy_node(node& target);

        /**
         * @brief Deep-copies @p source and its subtree into this scene under
         *        @p parent (the @ref root when null) and returns the copy.
         *
         * Every copied node takes its source's name, local pose and active
         * flag, and a copy of each component whose type can be copied — one
         * defining @c C @c clone() @c const, or else a copy-constructible
         * one; a component of neither kind is skipped with a warning, as is
         * one whose @c clone() returns an empty @c std::optional<C>. Copies
         * attach (@c on_attach) as @c add_component would. The subtree is
         * planned before anything is created, so cloning a node under its
         * own descendant copies the original subtree once; a transient child
         * (@ref node::is_transient) is left out with its subtree. Called while the
         * target scene is mid-traversal, the returned node exists (named and
         * posed) immediately and is populated at the next @ref apply_deferred.
         */
        node& clone(node& source, node* parent = nullptr);

        /** @brief Number of live nodes this scene owns (the root is not one). */
        std::size_t node_count() const noexcept;

        /**
         * @brief A node in this scene named @p name, or @c nullptr.
         *
         * An O(1) probe of the scene's name index, which holds every named
         * node scoped to this scene (linked under the root or not). When
         * several share the name, the one that has held it longest is
         * returned. The empty name is not indexed and finds nothing; for a
         * depth-first search of one subtree use @ref node::find.
         */
        node* find(core::string_id name);

        /**
         * @brief Invokes @p fn on every @c C in this scene, as one pass over
         *        @c C's pool.
         *
         * @p fn takes @c (node&, C&) or @c (C&). Every live @c C is visited,
         * active or not, linked under the root or not, in pool slot order
         * (neither creation nor hierarchy order); filter with
         * @ref node::is_effective_active where it matters. Marks a traversal
         * while it runs, so structural changes from @p fn defer (see the
         * class notes).
         */
        template<typename C, typename Fn>
        void each(Fn&& fn);

        /**
         * @brief A range over every node carrying all of @c C and @c Rest,
         *        yielding @c std::tuple<node&, C&, Rest&...>.
         *
         * @code
         * for (auto [owner, mesh, light] : scene.view<mesh_component, light_component>())
         * @endcode
         * Walks @c C's pool (so name the rarest type first) in slot order and
         * skips owners lacking any of @c Rest. The view marks a traversal of
         * this scene for as long as it lives; keep it to the loop.
         */
        template<typename C, typename... Rest>
        component_view<C, Rest...> view();

        /**
         * @brief Queues an arbitrary command for the next
         *        @ref apply_deferred.
         *
         * The typed helpers below are built on this. A command may queue
         * further commands; they run in the same drain.
         */
        void defer(std::function<void()> command);

        /**
         * @brief Queues the unlinking of @p target: detach it from its
         *        parent, free every component on it and its descendants
         *        (dispatching @c on_destroy), then invoke @p release.
         *
         * What @ref destroy_node does for a node the scene does not own:
         * @p release is where the owner frees the memory (e.g. erase the
         * @c unique_ptr holding the node). The node is not touched after
         * @p release runs, so deleting it there is safe. Without a release
         * callback the node survives as a detached, component-less subtree
         * the owner may reuse or delete later. @p target must stay alive until
         * the command has run — its @ref node::is_destroy_pending reports
         * @c true in the meantime — and a second call for a node already
         * pending is ignored.
         */
        void defer_destroy(node& target, std::function<void()> release = {});

        /** @brief Queues @c target.remove_component<C>() for the next @ref apply_deferred. */
        template<typename C>
        void defer_remove_component(node& target)
        {
            defer([&target] { target.remove_component<C>(); });
        }

        /**
         * @brief Queues a re-parent of @p target under @p new_parent, or a
         *        detach to world space when @p new_parent is @c nullptr.
         *
         * Applied through @ref node::add / @ref node::remove, so an ancestor
         * cycle is rejected (with an error logged) at that point. Moving a
         * scene-owned node under a node of another scene moves its ownership
         * there with it.
         */
        void defer_reparent(node& target, node* new_parent);

        /** @brief Queues @c target.set_active(active) for the next @ref apply_deferred. */
        void defer_set_active(node& target, bool active);

        /**
         * @brief Applies every queued command now, in queue order, including
         *        any a command queues while running, then frees the nodes the
         *        destroy commands retired.
         *
         * Callable directly from outside a traversal (e.g. after a batch of
         * explicit deferrals). The engine's scheduler drains through
         * @ref scene_manager::apply_deferred instead, which drains every
         * loaded scene before freeing any retired node, so a command one
         * scene holds never outlives a node another scene retired. Logs an
         * error and leaves the queue untouched if a traversal is in
         * progress.
         */
        void apply_deferred();

        /** @brief Number of commands waiting to be applied. */
        std::size_t pending_command_count() const noexcept;

        /** @brief True while a walk that dispatches component hooks or iterates a pool is on the stack. */
        bool is_traversing() const noexcept;

        /**
         * @brief The @ref rendering_engine::render_world this scene's
         *        components attach lights, cameras and helpers into, or
         *        @c nullptr for a scene the scene manager has not wired up
         *        yet.
         *
         * A component's @c on_attach reaches it through
         * @c owner.scene()->world() rather than a global, so a game module
         * that creates a light or camera directly does the same.
         */
        rendering_engine::render_world* world() const noexcept
        {
            return m_world;
        }

        /**
         * @brief Sets the render_world this scene feeds.
         *
         * Called once by @ref runtime::scene_manager as it creates the
         * scene, before anything attaches a component to it.
         */
        void set_world(rendering_engine::render_world* world) noexcept
        {
            m_world = world;
        }

        /**
         * @brief The services of the engine whose scene manager created this
         *        scene, or @c nullptr for a scene no engine created (a unit
         *        test's).
         *
         * A behaviour reaches its engine through its node's scene
         * (@ref runtime::behavior::services) rather than a global.
         */
        const engine_services* services() const noexcept
        {
            return m_services;
        }

        /**
         * @brief Sets the services this scene hands its behaviours.
         *
         * Called once by @ref runtime::scene_manager as it creates the
         * scene, before anything attaches a component to it.
         */
        void set_services(const engine_services* services) noexcept
        {
            m_services = services;
        }

        /**
         * @brief The scene file this scene was loaded from (a VFS path, see
         *        @c runtime::load_scene), or an empty path for a scene built
         *        in code; where saving the scene writes it back by default.
         */
        const std::filesystem::path& source_path() const noexcept
        {
            return m_source_path;
        }

        /** @brief Sets @ref source_path; @c runtime::load_scene calls it as it loads a file. */
        void set_source_path(std::filesystem::path path)
        {
            m_source_path = std::move(path);
        }

        /**
         * @brief Whether the scene's file is in the split form, one file per
         *        top-level object (runtime/scene_serializer.hpp), which is the
         *        form saving it writes; false for a scene built in code.
         */
        bool source_split() const noexcept
        {
            return m_source_split;
        }

        /** @brief Sets @ref source_split; @c runtime::load_scene and a save that converts the scene call it. */
        void set_source_split(bool split) noexcept
        {
            m_source_split = split;
        }

        /**
         * @brief The objects of the scene's split file this scene holds back:
         *        those a partial load left out or that were unloaded since
         *        (runtime/scene_serializer.hpp, @c load_scene_objects), by
         *        object GUID. A save leaves their object files as they are;
         *        empty for a scene loaded whole.
         *
         * A scene built from this one's nodes that keeps its
         * @ref source_path and may be saved takes these too, so that its
         * save knows what it leaves out.
         */
        const std::set<core::guid>& held_back_objects() const noexcept
        {
            return m_held_back_objects;
        }

        /** @brief Sets @ref held_back_objects; the partial loads of runtime/scene_serializer.hpp do. */
        void set_held_back_objects(std::set<core::guid> objects)
        {
            m_held_back_objects = std::move(objects);
        }

        /**
         * @brief The object files this scene loaded an object from or wrote,
         *        and those its saves kept for the objects it holds back, by
         *        the scene file they belong to; the loads and saves of
         *        runtime/scene_serializer.hpp keep them.
         *
         * They tell a save which files are of objects removed from the
         * scene, the only ones it deletes: any other there could not be read
         * or was added since the load, and stays. A scene built from this
         * one's nodes that takes its @ref source_path has none of its own, so
         * a save of it to that path deletes nothing.
         */
        std::map<std::filesystem::path, own_object_files>& own_files() noexcept
        {
            return m_own_object_files;
        }

        /** @brief A node the level file gave this scene, as save games know it (runtime/save_game.hpp). */
        struct level_node
        {
            /** @brief The node; empty once it is destroyed. */
            node_handle node;
            /** @brief Its save key as the level loaded, unique within the scene. */
            std::string key;
            /** @brief Whether a @c save_component marked it as the level loaded. */
            bool marked{false};
        };

        /**
         * @brief Every node the level file gave this scene, in hierarchy
         *        order, with its save key: what a save game recognises a
         *        level node by, whenever it was marked, and finds the
         *        destroyed ones of (runtime/save_game.hpp). Empty for a scene
         *        no level file gave.
         */
        const std::vector<level_node>& level_nodes() const noexcept
        {
            return m_level_nodes;
        }

        /** @brief Sets @ref level_nodes; @c runtime::mark_save_baseline calls it. */
        void set_level_nodes(std::vector<level_node> nodes)
        {
            m_level_nodes = std::move(nodes);
        }

        /**
         * @brief Pools backing every node's components.
         *
         * One @ref core::pool per component type; nodes hold handles
         * into it rather than owning component data. Declared before @ref root
         * so it outlives the node tree and is still alive when nodes free their
         * components during teardown.
         */
        component_store components;

        /**
         * @brief Root of the scene hierarchy.
         *
         * Sits at world origin with identity transform and is wired to
         * @ref components, so nodes added under it (directly or transitively)
         * inherit the store and can carry components. It has no special
         * behaviour beyond being a conventional, always-present parent, and is
         * not one of the scene-owned nodes @ref create_node hands out.
         */
        node root;

    private:
        friend struct node;
        friend struct scene_manager;

        // Name index maintenance, driven by node on every change of name or
        // of scene.
        void index_name(node& target);
        void unindex_name(node& target);

        // The stamp of the walk, after walking again if any link or active
        // flag changed since the latest one.
        uint64_t current_walk();

        // Walks the tree from the root: lists the nodes it reaches in
        // m_walk_nodes and stamps their visit marks with a fresh stamp,
        // which becomes m_walk_stamp.
        void walk();

        // One node of the walk and its subtree.
        void visit(node& target, uint64_t stamp);

        // Unlinks @p target and frees the components of its subtree.
        void unlink_and_strip(node& target);

        // Queues the scene-owned nodes of @p target's subtree for freeing by
        // their owning scene, children before parents.
        void collect_doomed(node& target);

        // Frees what collect_doomed queued here.
        void free_doomed();

        // Runs the queued commands, round after round, until the queue is
        // quiet. False when a traversal is in progress or the commands kept
        // re-queueing, in which case nothing retired may be freed yet.
        bool drain_commands();

        // Records this scene as the owner of @p target, a pooled node.
        void adopt(node& target);

        // Drops @p target, a node this scene owns, from its owned list.
        void disown(node& target);

        // Moves the ownership of @p target, a pooled node another scene owns,
        // to this scene; called as the node is linked into this scene.
        void take_ownership(node& target);

        // Destroys a node this scene owns and recycles its pool slot.
        void free_node(node& target);

        // Teardown shared by quit and the destructor.
        void release_all();

        // Copies @p source's subtree (components, children, flags) onto the
        // fresh node @p copy.
        void clone_contents(node& source, node& copy);

        // The render_world this scene's components attach to; see @ref world.
        rendering_engine::render_world* m_world{nullptr};
        // The services of the engine that created the scene (see services).
        const engine_services* m_services{nullptr};
        // The scene file the scene was loaded from (see source_path).
        std::filesystem::path m_source_path;
        // Whether that file is in the split form (see source_split).
        bool m_source_split{false};
        // The objects of that file the scene leaves out (see held_back_objects).
        std::set<core::guid> m_held_back_objects;
        // The object files that are the scene's own (see own_files).
        std::map<std::filesystem::path, own_object_files> m_own_object_files;
        // The nodes the level gave the scene (see level_nodes).
        std::vector<level_node> m_level_nodes;

        // The latest walk: its stamp (0 before the first), the nodes it
        // reached in walk order, and the node::structure_version it was
        // taken at.
        uint64_t m_walk_stamp{0};
        std::vector<node*> m_walk_nodes;
        uint64_t m_walked_structure{0};

        // The node::change_epoch and the walk of the latest
        // propagate_transforms pass.
        uint64_t m_settled_epoch{0};
        uint64_t m_settled_walk{0};
    };

    /**
     * @brief Range over every node carrying all of @c C and @c Rest in a
     *        scene; see @ref scene::view.
     *
     * Not copyable or movable (it holds the traversal marker); use it in
     * place, as a range-for subject or through @ref each.
     */
    template<typename C, typename... Rest>
    struct component_view
    {
        using value_type = std::tuple<node&, C&, Rest&...>;

        struct iterator
        {
            using iterator_category = std::forward_iterator_tag;
            using difference_type = std::ptrdiff_t;
            using value_type = component_view::value_type;
            using reference = value_type;

            iterator() = default;

            value_type operator*() const
            {
                node& owner = *m_pool->owner_at(m_it.handle().index).owner;
                return value_type{owner, *m_it, *owner.get_component<Rest>()...};
            }

            iterator& operator++()
            {
                ++m_it;
                settle();
                return *this;
            }

            iterator operator++(int)
            {
                iterator copy = *this;
                ++*this;
                return copy;
            }

            bool operator==(const iterator& other) const noexcept
            {
                return m_it == other.m_it;
            }

            bool operator!=(const iterator& other) const noexcept
            {
                return !(*this == other);
            }

        private:
            friend struct component_view;

            using pool_type = component_store::typed_pool<C>;
            using pool_iterator = typename core::pool<C>::iterator;

            iterator(pool_type* pool, pool_iterator it, pool_iterator end) : m_pool{pool}, m_it{it}, m_end{end}
            {
                settle();
            }

            // Advances past components with no owner or whose owner lacks
            // one of the other types.
            void settle()
            {
                while (m_it != m_end && !matches())
                {
                    ++m_it;
                }
            }

            bool matches() const
            {
                const node* owner = m_pool->owner_at(m_it.handle().index).owner;
                return owner != nullptr && (owner->has_component<Rest>() && ...);
            }

            pool_type* m_pool{nullptr};
            pool_iterator m_it{};
            pool_iterator m_end{};
        };

        component_view(const component_view&) = delete;
        component_view& operator=(const component_view&) = delete;

        iterator begin()
        {
            return m_pool != nullptr ? iterator{m_pool, m_pool->data.begin(), m_pool->data.end()} : iterator{};
        }

        iterator end()
        {
            return m_pool != nullptr ? iterator{m_pool, m_pool->data.end(), m_pool->data.end()} : iterator{};
        }

        /** @brief Invokes @c fn(node&, C&, Rest&...) for every match. */
        template<typename Fn>
        void each(Fn&& fn)
        {
            for (value_type entry : *this)
            {
                std::apply(fn, entry);
            }
        }

    private:
        friend struct scene;

        explicit component_view(scene& scene) : m_scope{&scene}, m_pool{scene.components.find_pool<C>()} {}

        scene::traversal_scope m_scope;
        component_store::typed_pool<C>* m_pool;
    };

    template<typename C, typename Fn>
    void scene::each(Fn&& fn)
    {
        traversal_scope traversal{this};
        components.each<C>(std::forward<Fn>(fn));
    }

    template<typename C, typename Fn>
    void scene::each_visited(Fn&& fn)
    {
        traversal_scope traversal{this};
        components.each_visited<C>(current_walk(), std::forward<Fn>(fn));
    }

    template<typename C, typename... Rest>
    component_view<C, Rest...> scene::view()
    {
        return component_view<C, Rest...>{*this};
    }
} // namespace runtime
