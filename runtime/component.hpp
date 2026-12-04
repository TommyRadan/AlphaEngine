// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component.hpp
 * @brief Component handles and the per-scene store that pools component data.
 *
 * A @ref node (the entity) owns no component data directly: it holds
 * @ref component_handle values that index pools owned by the scene's
 * @ref component_store. This is the "subsystem pools the storage, the entity
 * holds a handle" model — one @ref core::pool per component type,
 * indexed by the type's @ref runtime::component_type_id. Component types are
 * plain structs; any default + copy/move-constructible struct can be used as
 * a component without registering it anywhere first: its id is handed out
 * the first time it is named.
 *
 * Each pool also records which node owns every live component, so the scene
 * can walk one type's pool as a unit — dispatching @c on_fixed_update and
 * @c on_update per type (@ref runtime::scene::fixed_update,
 * @ref runtime::scene::update) or answering "every @c mesh_component"
 * (@ref runtime::scene::each / @ref runtime::scene::view) — rather than
 * chasing the node tree.
 *
 * **Update order.** A component's @c on_fixed_update runs in the scheduler's
 * @c stage::scripts_fixed and its @c on_update in @c stage::update (see
 * runtime/scheduler.hpp). Within those stages the types run in the order they
 * declare, lowest first, with a @c static @c constexpr @c int member named
 * @c update_order (see @ref runtime::update_order_of and
 * @ref runtime::component_order); a type that declares none runs at
 * @ref runtime::component_order::behaviors. The order is a property of the
 * type: the same in every scene and every frame, whatever order components
 * were added in.
 */

#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/log.hpp>
#include <core/pool.hpp>
#include <core/type_key.hpp>

namespace runtime
{
    struct node;
    struct scene;

    template<typename C, typename... Rest>
    struct component_view;

    namespace detail
    {
        // Makes an empty pool for one component type, as a new
        // component_store::pool_base (see new_component_pool).
        using component_pool_factory = void* (*)();

        // The component type id of @p type: the one handed out when any
        // binary first named the type (by its core::type_key), else the
        // next free one; see component_type_id. @p make_pool makes the
        // type's pool; the table keeps the first binary's, so a store's
        // pool for a type is that binary's code.
        ALPHA_API uint32_t register_component_type(const std::type_info& type, component_pool_factory make_pool);

        // A new empty pool for the component type @p type, made by the
        // factory of the binary that named the type first; null for an id
        // no type has been given, or one forgotten.
        ALPHA_API void* make_component_pool(uint32_t type);

        // The factory component_type_id<C> hands the table; defined after
        // component_store.
        template<typename C>
        void* new_component_pool();
    } // namespace detail

    /**
     * @brief The process-wide id of component type @c C: a small integer,
     *        dense from 0, handed out the first time @c C is named.
     *
     * What a @ref component_store indexes its pools by and a @ref node its
     * components by, so finding a node's @c C, or the pool of @c C, is an
     * array lookup rather than a search. Thread-safe; stable for the life of
     * the process, but not across runs (it follows the order types are first
     * used), so it is never saved.
     *
     * The engine hands the id out by the type's @ref core::type_key, so the
     * engine library and the game code built on it agree on it; the static
     * here caches it per binary.
     */
    template<typename C>
    uint32_t component_type_id() noexcept
    {
        static const uint32_t id = detail::register_component_type(typeid(C), &detail::new_component_pool<C>);
        return id;
    }

    /**
     * @brief The type a @ref component_type_id stands for, or @c typeid(void)
     *        for an id no type has been given.
     *
     * The @c std::type_index is the one of the binary that named the type
     * first, so it is valid while that binary is loaded: the engine names
     * its own component types as it registers them
     * (@ref runtime::default_type_registry), and a type a module library
     * defines is forgotten before the library unloads
     * (@ref forget_component_types), then reads as @c typeid(void) until a
     * binary names it again — the library's next build, after a reload.
     */
    ALPHA_API std::type_index component_type_info(uint32_t id);

    /**
     * @brief The @c std::type_info behind @ref component_type_info, whose
     *        address says which binary's image holds it: @c typeid(void)
     *        for an id no type has been given, or one forgotten.
     */
    ALPHA_API const std::type_info& component_type_information(uint32_t id);

    /**
     * @brief Forgets the type information of every component type @p owned
     *        says is in an image about to be unloaded (a module library's),
     *        keeping its id and its @ref core::type_key: the type reads as
     *        @c typeid(void) from @ref component_type_info until a binary
     *        names it again, which hands that binary's type information to
     *        the same id.
     * @return How many types were forgotten.
     */
    ALPHA_API std::size_t forget_component_types(const std::function<bool(const std::type_info&)>& owned);

    /**
     * @brief The @ref core::type_key of the type a @ref component_type_id
     *        stands for, or a zero key for an id no type has been given.
     *        What to compare a component type by: a @c std::type_index
     *        from another binary may compare unequal for the same type.
     */
    ALPHA_API core::type_key component_type_key(uint32_t id);

    /**
     * @brief The update orders of the engine's component types with update
     *        hooks, for a game type that places its own hooks before or
     *        after them (see the file notes).
     */
    namespace component_order
    {
        /**
         * @brief @c behavior_component: every behaviour's @c on_fixed_update
         *        and @c on_update. Also the order of a type that declares
         *        none.
         */
        inline constexpr int behaviors = 0;
    } // namespace component_order

    /**
     * @brief Where @c C's @c on_fixed_update and @c on_update run among the
     *        component types of their stage: @c C::update_order when the
     *        type declares one (a @c static @c constexpr @c int), else
     *        @ref component_order::behaviors.
     *
     * Lower runs first. Types of equal order run in an order fixed by the
     * types themselves (their implementation-defined type names) — the same
     * in every scene and frame, but not specified — so a type that must see
     * another's result in the same frame declares a higher order than it.
     */
    template<typename C>
    constexpr int update_order_of() noexcept
    {
        if constexpr (requires {
                          { C::update_order } -> std::convertible_to<int>;
                      })
        {
            return static_cast<int>(C::update_order);
        }
        else
        {
            return component_order::behaviors;
        }
    }

    /**
     * @brief Untyped handle into a @ref component_store pool.
     *
     * Mirrors @ref core::pool_handle but drops the type tag so a
     * @ref node can hold handles to components of different types in one list;
     * the store re-types it on access using the component's @ref component_type_id.
     * A default-constructed handle (@c generation == 0) is invalid.
     */
    struct component_handle
    {
        uint32_t index{0};
        uint32_t generation{0};

        bool valid() const noexcept
        {
            return generation != 0;
        }
    };

    /**
     * @brief Where a node stood in the most recent walk of its scene.
     *
     * Written by the scene's walk of the tree, which runs again only once
     * the structure has changed (see @ref runtime::scene): @c stamp names
     * the walk that reached the node (it is only reached while effectively
     * active and linked under the scene root) and @c order is its
     * depth-first position in that walk. The store reads it to dispatch @c on_fixed_update and
     * @c on_update per component type — and @ref component_store::each_visited
     * to visit one type — to owners the walk reached, parents before
     * children. Lives in the node; the store keeps a pointer to it beside
     * each component's owner.
     */
    struct visit_mark
    {
        uint64_t stamp{0};
        uint32_t order{0};
    };

    /**
     * @brief Owns one @ref core::pool per component type for a scene.
     *
     * Created and owned by @ref runtime::scene; @ref node funnels its
     * @c add_component / @c get_component / @c remove_component calls through
     * here. Type-erased so the store needs no compile-time list of component
     * types — a pool is created lazily the first time a given type is added,
     * and the per-type @c on_fixed_update and @c on_update dispatches run the
     * types with those hooks by their declared order (@ref update_order_of),
     * not by when they first appeared. Pools are
     * found by @ref component_type_id, and their storage never moves, so a
     * pointer to a component stays valid until that component is removed,
     * whatever is added meanwhile.
     *
     * Destroying the store dispatches @c on_destroy to every component still
     * alive in it (in pool slot order) before their values are destroyed, so a
     * component whose node outlives the scene still unwinds its external
     * registrations. Not copyable or movable: nodes hold the store's address.
     */
    struct ALPHA_API component_store
    {
        component_store() = default;

        component_store(const component_store&) = delete;
        component_store& operator=(const component_store&) = delete;
        component_store(component_store&&) = delete;
        component_store& operator=(component_store&&) = delete;

        /**
         * @brief The scene this store belongs to, or @c nullptr for a
         *        standalone store (one built outside a @ref runtime::scene,
         *        e.g. by a test).
         *
         * Nodes reach their scene — and its deferred command queue — through
         * their store, so a component's @c on_update can call
         * @c owner.scene()->destroy_node(owner).
         */
        runtime::scene* scene() const noexcept
        {
            return m_scene;
        }

        /**
         * @brief Stores @p value in the pool for @c C and returns its handle.
         *
         * The component has no owning node, so the per-type @c on_update
         * dispatch and @ref each skip it; @ref node::add_component is the way
         * to give a node a component.
         */
        template<typename C>
        component_handle add(C value)
        {
            return insert<C>(std::move(value), owner_record{});
        }

        /** @brief Pointer to the @c C named by @p handle, or @c nullptr if absent/stale. */
        template<typename C>
        C* get(component_handle handle) noexcept
        {
            typed_pool<C>* typed = find_pool<C>();
            return typed != nullptr ? typed->data.get(make_handle<C>(handle)) : nullptr;
        }

        /** @brief Frees the @c C named by @p handle. No-op if absent/stale. */
        template<typename C>
        void remove(component_handle handle) noexcept
        {
            erase(component_type_id<C>(), handle);
        }

        /** @brief Number of live @c C components in this store. */
        template<typename C>
        std::size_t count() const noexcept
        {
            const pool_base* typed = pool_at(component_type_id<C>());
            return typed != nullptr ? static_cast<const typed_pool<C>&>(*typed).data.size() : 0;
        }

        /**
         * @brief Invokes @p fn on every live @c C, in pool slot order.
         *
         * @p fn takes either @c (node&, C&) — called for each component a
         * node owns — or @c (C&) — called for every component, owned or
         * not. Slot order is neither insertion nor hierarchy order. @p fn may
         * add a @c C — the pool's storage never moves — which the walk may or
         * may not reach, depending on the slot it lands in; removing one is
         * fine. @ref runtime::scene::each wraps this in a traversal so the
         * node APIs defer what must wait for it.
         */
        template<typename C, typename Fn>
        void each(Fn&& fn)
        {
            typed_pool<C>* typed = find_pool<C>();
            if (typed == nullptr)
            {
                return;
            }
            for (auto it = typed->data.begin(); it != typed->data.end(); ++it)
            {
                if constexpr (std::is_invocable_v<Fn&, node&, C&>)
                {
                    if (node* owner = typed->owner_at(it.handle().index).owner)
                    {
                        fn(*owner, *it);
                    }
                }
                else
                {
                    fn(*it);
                }
            }
        }

        /**
         * @brief Type-erased erase used by @ref node teardown.
         *
         * Lets a node free its components without naming each type — it only
         * keeps the @ref component_type_id recorded when the component was added.
         * Dispatches the component's @c on_destroy first, if it defines one.
         */
        void erase(uint32_t type, component_handle handle) noexcept
        {
            if (pool_base* typed = pool_at(type))
            {
                typed->erase(handle);
            }
        }

        /**
         * @brief Moves the component named by @p type / @p handle into
         *        @p target's pool for the same type and returns its new handle.
         *
         * Used by @ref node::set_store when a populated node is re-parented
         * into another scene. The value is moved, not destroyed, so neither
         * @c on_destroy nor @c on_attach fires: the component keeps whatever
         * external registrations it made (they key off the node's transform
         * and the heap objects the component owns, both of which survive the
         * move). Returns an invalid handle if @p handle is stale; returns
         * @p handle unchanged when @p target is this store.
         */
        component_handle migrate(uint32_t type, component_handle handle, component_store& target)
        {
            if (&target == this)
            {
                return handle;
            }
            pool_base* typed = pool_at(type);
            return typed != nullptr ? typed->migrate(handle, target) : component_handle{};
        }

        /**
         * @brief Type-erased per-node update used by @ref node::update_subtree.
         *
         * Dispatches to the component's @c on_update(node&) if it defines one.
         * The scene's own per-frame update does not come through here — it
         * runs each type's pool as a unit via @ref update_visited.
         */
        void update(uint32_t type, component_handle handle, node& owner) noexcept
        {
            if (pool_base* typed = pool_at(type))
            {
                typed->update(handle, owner);
            }
        }

        /**
         * @brief Per-type @c on_update dispatch for one scene update.
         *
         * For each component type that defines @c on_update(node&) — by
         * declared order (@ref update_order_of) — walks that type's pool and
         * calls @c on_update on every component whose owner the walk stamped
         * with @p stamp (see @ref visit_mark), owners ordered as the walk met
         * them: parents before children, siblings in insertion order. Types
         * without the hook cost nothing. @p dispatch names this dispatch,
         * unique among every dispatch and walk: a component a hook adds
         * during it is skipped until the next dispatch.
         */
        void update_visited(uint64_t stamp, uint64_t dispatch)
        {
            run_dispatch(m_update_pools, stamp, dispatch, &pool_base::update_visited);
        }

        /**
         * @brief Per-type @c on_fixed_update dispatch for one fixed step:
         *        @ref update_visited for components that define
         *        @c on_fixed_update(node&), in the same type and walk order.
         */
        void fixed_update_visited(uint64_t stamp, uint64_t dispatch)
        {
            run_dispatch(m_fixed_pools, stamp, dispatch, &pool_base::fixed_update_visited);
        }

        /** @brief True when some component type in this store defines @c on_update. */
        bool has_update_hooks() const noexcept
        {
            return !m_update_pools.empty();
        }

        /** @brief True when some component type in this store defines @c on_fixed_update. */
        bool has_fixed_update_hooks() const noexcept
        {
            return !m_fixed_pools.empty();
        }

        /**
         * @brief The stamp of the per-type hook dispatch that is running
         *        (the @c dispatch of @ref update_visited), or 0 outside one.
         *
         * What a component that holds several items of its own (a
         * @ref behavior_component's behaviours) compares an item's birth
         * against, so one added during a walk first runs on the next walk,
         * as a component added then does.
         */
        uint64_t dispatch_stamp() const noexcept
        {
            return m_dispatch_stamp;
        }

        /**
         * @brief True when component type @p a (a @ref component_type_id)
         *        runs its update hooks before type @p b: by declared order,
         *        then by type name. False for a type this store has no pool
         *        for.
         */
        bool runs_before(uint32_t a, uint32_t b) const noexcept
        {
            const pool_base* first = pool_at(a);
            const pool_base* second = pool_at(b);
            return first != nullptr && second != nullptr && dispatch_less(first, second);
        }

        /**
         * @brief Invokes @p fn(node&, C&) on every @c C whose owner the walk
         *        stamped with @p stamp, in walk order (parents before
         *        children, siblings in insertion order).
         *
         * What an engine system uses to visit one component type the way the
         * per-type dispatches do. @p fn must not add a @c C.
         */
        template<typename C, typename Fn>
        void each_visited(uint64_t stamp, Fn&& fn)
        {
            if (typed_pool<C>* typed = find_pool<C>())
            {
                typed->visit(stamp, 0, fn, false);
            }
        }

        /**
         * @brief Type-erased active/visible toggle used by @ref node::set_active.
         *
         * Dispatches to the component's @c on_active_changed(node&, bool) if it
         * defines one, so components that own external state (a render
         * proxy) can show or hide it when a subtree is enabled/disabled.
         */
        void set_active(uint32_t type, component_handle handle, node& owner, bool active) noexcept
        {
            if (pool_base* typed = pool_at(type))
            {
                typed->set_active(handle, owner, active);
            }
        }

        /**
         * @brief Drops the pools of the component types @p doomed names that
         *        hold no component any more, as those of a module library's
         *        types before the library unloads: a pool is made by the
         *        code of the binary that named its type first.
         * @return How many pools were dropped.
         */
        std::size_t drop_pools(const std::function<bool(uint32_t type)>& doomed)
        {
            std::size_t dropped = 0;
            for (std::size_t type = 0; type < m_pools.size(); ++type)
            {
                pool_base* typed = m_pools[type].get();
                if (typed == nullptr || typed->size() != 0 || !doomed(static_cast<uint32_t>(type)))
                {
                    continue;
                }
                std::erase(m_update_pools, typed);
                std::erase(m_fixed_pools, typed);
                m_pools[type].reset();
                ++dropped;
            }
            return dropped;
        }

    private:
        // The owning scene installs itself here on construction; nodes insert
        // with an owner and clone through the private entry points below.
        friend struct scene;
        friend struct node;
        template<typename C, typename... Rest>
        friend struct component_view;
        template<typename C>
        friend void* detail::new_component_pool();

        // Who owns a pooled component: the node, and where that node's
        // update-walk mark lives. Both null for a component added straight
        // to the store (@ref add). @c born is the stamp of the hook dispatch
        // the component was added during, 0 outside one: that dispatch skips
        // it.
        struct owner_record
        {
            node* owner{nullptr};
            const visit_mark* visit{nullptr};
            uint64_t born{0};
        };

        // Marks the per-type hook dispatch stamped @p stamp in progress, so
        // components inserted meanwhile are born in it.
        struct dispatch_scope
        {
            dispatch_scope(component_store& store, uint64_t stamp) noexcept
                : m_store{store}, m_outer{store.m_dispatch_stamp}
            {
                m_store.m_dispatch_stamp = stamp;
            }

            ~dispatch_scope()
            {
                m_store.m_dispatch_stamp = m_outer;
            }

            dispatch_scope(const dispatch_scope&) = delete;
            dispatch_scope& operator=(const dispatch_scope&) = delete;

        private:
            component_store& m_store;
            uint64_t m_outer;
        };

        struct ALPHA_API pool_base
        {
            pool_base(int order, const char* name) noexcept : update_order{order}, type_name{name} {}
            virtual ~pool_base() = default;

            pool_base(const pool_base&) = delete;
            pool_base& operator=(const pool_base&) = delete;

            // The type's declared update order and its name, which breaks
            // ties between equal orders (see update_order_of).
            int update_order;
            const char* type_name;

            virtual void erase(component_handle handle) noexcept = 0;
            virtual component_handle migrate(component_handle handle, component_store& target) = 0;
            virtual component_handle
            clone_into(component_handle handle, component_store& target, owner_record owner) = 0;
            virtual void attach(component_handle handle, node& owner) = 0;
            virtual void update(component_handle handle, node& owner) noexcept = 0;
            virtual void update_visited(uint64_t stamp, uint64_t dispatch) = 0;
            virtual void fixed_update_visited(uint64_t stamp, uint64_t dispatch) = 0;
            virtual void set_active(component_handle handle, node& owner, bool active) noexcept = 0;
            virtual std::size_t size() const noexcept = 0;
        };

        template<typename C>
        struct typed_pool final : pool_base
        {
            static constexpr bool has_update = requires(C& c, node& n) { c.on_update(n); };
            static constexpr bool has_fixed_update = requires(C& c, node& n) { c.on_fixed_update(n); };

            typed_pool() noexcept : pool_base{update_order_of<C>(), typeid(C).name()} {}

            core::pool<C> data;

            // Parallel to data's slots, indexed by slot index.
            std::vector<owner_record> owners;

            // Scratch for visit, kept to reuse its capacity.
            struct ordered_handle
            {
                uint32_t order;
                typename core::pool<C>::handle handle;
            };
            std::vector<ordered_handle> visit_order;

            // The store is going away with components still alive in it (a
            // node that outlives its scene, or the scene itself tearing down
            // with nodes attached). Give each one its on_destroy before the
            // pool destroys the values, exactly as erase() would have; the
            // pool member is destroyed after this body runs.
            ~typed_pool() override
            {
                if constexpr (requires(C& c) { c.on_destroy(); })
                {
                    data.for_each([](C& c) { c.on_destroy(); });
                }
            }

            owner_record owner_at(uint32_t index) const noexcept
            {
                return index < owners.size() ? owners[index] : owner_record{};
            }

            std::size_t size() const noexcept override
            {
                return data.size();
            }

            void set_owner(uint32_t index, owner_record record)
            {
                if (index >= owners.size())
                {
                    owners.resize(static_cast<std::size_t>(index) + 1);
                }
                owners[index] = record;
            }

            void erase(component_handle handle) noexcept override
            {
                auto h = make_handle<C>(handle);
                // Give components that manage external state (e.g. a render
                // proxy) a chance to unwind it before the slot — and the
                // data it owns — is freed. Plain-data components define no
                // on_destroy and skip this entirely.
                if constexpr (requires(C& c) { c.on_destroy(); })
                {
                    if (C* c = data.get(h))
                    {
                        c->on_destroy();
                    }
                }
                if (data.contains(h))
                {
                    data.erase(h);
                    owners[h.index] = owner_record{};
                }
            }

            component_handle migrate(component_handle handle, component_store& target) override
            {
                auto h = make_handle<C>(handle);
                C* c = data.get(h);
                if (c == nullptr)
                {
                    return component_handle{};
                }
                // Move the value across first so a throwing insert leaves the
                // source intact; the slot here is then freed without any
                // on_destroy — the component lives on in the target pool.
                component_handle moved = target.insert<C>(std::move(*c), owners[h.index]);
                data.erase(h);
                owners[h.index] = owner_record{};
                return moved;
            }

            // Copies the component into @p target for @p owner, through the
            // type's clone() when it has one, else its copy constructor. A
            // clone() returning std::optional<C> may decline with an empty
            // one (explaining why itself), which leaves the component off the
            // copy. The copy is made before the insert, which may grow this
            // very pool. on_attach is left to the caller, once the node has
            // recorded the handle (the same order add_component uses).
            component_handle clone_into(component_handle handle, component_store& target, owner_record owner) override
            {
                const C* source = data.get(make_handle<C>(handle));
                if (source == nullptr)
                {
                    return component_handle{};
                }
                if constexpr (requires(const C& c) {
                                  { c.clone() } -> std::convertible_to<C>;
                              })
                {
                    C copy = source->clone();
                    return target.insert<C>(std::move(copy), owner);
                }
                else if constexpr (requires(const C& c) {
                                       { c.clone() } -> std::same_as<std::optional<C>>;
                                   })
                {
                    std::optional<C> copy = source->clone();
                    if (!copy.has_value())
                    {
                        return component_handle{};
                    }
                    return target.insert<C>(std::move(*copy), owner);
                }
                else if constexpr (std::is_copy_constructible_v<C>)
                {
                    C copy = *source;
                    return target.insert<C>(std::move(copy), owner);
                }
                else
                {
                    (void)target;
                    (void)owner;
                    LOG_WRN("runtime::component_store: component type '%s' has no clone() and is not copyable; "
                            "left off the clone",
                            typeid(C).name());
                    return component_handle{};
                }
            }

            void attach(component_handle handle, node& owner) override
            {
                if constexpr (requires(C& c, node& n) { c.on_attach(n); })
                {
                    if (C* c = data.get(make_handle<C>(handle)))
                    {
                        c->on_attach(owner);
                    }
                }
            }

            void update(component_handle handle, node& owner) noexcept override
            {
                if constexpr (requires(C& c, node& n) { c.on_update(n); })
                {
                    if (C* c = data.get(make_handle<C>(handle)))
                    {
                        c->on_update(owner);
                    }
                }
            }

            // Calls fn(node&, C&) on every component whose owner the walk
            // stamped with @p stamp, in walk order; with @p skip_born, not on
            // one added during the hook dispatch stamped @p dispatch.
            template<typename Fn>
            void visit(uint64_t stamp, uint64_t dispatch, Fn& fn, bool skip_born)
            {
                // Borrow the scratch list (a hook that re-enters the walk
                // finds it empty rather than reshuffled under us).
                std::vector<ordered_handle> pending;
                pending.swap(visit_order);
                pending.clear();

                // One contiguous pass over the pool picks out the components
                // whose owner this walk reached...
                for (auto it = data.begin(); it != data.end(); ++it)
                {
                    const owner_record record = owner_at(it.handle().index);
                    if (record.visit != nullptr && record.visit->stamp == stamp &&
                        !(skip_born && record.born == dispatch))
                    {
                        pending.push_back(ordered_handle{record.visit->order, it.handle()});
                    }
                }

                // ...and they run in walk order, parents before children.
                // Slot order usually follows creation order, which usually
                // follows the tree, so the sort is mostly skipped.
                auto by_order = [](const ordered_handle& a, const ordered_handle& b) { return a.order < b.order; };
                if (!std::is_sorted(pending.begin(), pending.end(), by_order))
                {
                    std::sort(pending.begin(), pending.end(), by_order);
                }

                for (const ordered_handle& entry : pending)
                {
                    // Re-resolved: an earlier call may have freed it (a node
                    // destroyed mid-walk in a release build).
                    if (C* c = data.get(entry.handle))
                    {
                        fn(*owners[entry.handle.index].owner, *c);
                    }
                }
                visit_order.swap(pending);
            }

            void update_visited(uint64_t stamp, uint64_t dispatch) override
            {
                if constexpr (requires(C& c, node& n) { c.on_update(n); })
                {
                    auto hook = [](node& owner, C& c) { c.on_update(owner); };
                    visit(stamp, dispatch, hook, true);
                }
                else
                {
                    (void)stamp;
                    (void)dispatch;
                }
            }

            void fixed_update_visited(uint64_t stamp, uint64_t dispatch) override
            {
                if constexpr (requires(C& c, node& n) { c.on_fixed_update(n); })
                {
                    auto hook = [](node& owner, C& c) { c.on_fixed_update(owner); };
                    visit(stamp, dispatch, hook, true);
                }
                else
                {
                    (void)stamp;
                    (void)dispatch;
                }
            }

            void set_active(component_handle handle, node& owner, bool active) noexcept override
            {
                if constexpr (requires(C& c, node& n, bool a) { c.on_active_changed(n, a); })
                {
                    if (C* c = data.get(make_handle<C>(handle)))
                    {
                        c->on_active_changed(owner, active);
                    }
                }
            }
        };

        template<typename C>
        static typename core::pool<C>::handle make_handle(component_handle handle) noexcept
        {
            return typename core::pool<C>::handle{handle.index, handle.generation};
        }

        template<typename C>
        component_handle insert(C value, owner_record owner)
        {
            typed_pool<C>& typed = pool_for<C>();
            auto h = typed.data.insert(std::move(value));
            owner.born = m_dispatch_stamp;
            typed.set_owner(h.index, owner);
            return component_handle{h.index, h.generation};
        }

        // Type-erased clone / attach used by node's clone path.
        component_handle clone_into(uint32_t type, component_handle handle, component_store& target, owner_record owner)
        {
            pool_base* typed = pool_at(type);
            return typed != nullptr ? typed->clone_into(handle, target, owner) : component_handle{};
        }

        void attach(uint32_t type, component_handle handle, node& owner)
        {
            if (pool_base* typed = pool_at(type))
            {
                typed->attach(handle, owner);
            }
        }

        template<typename C>
        typed_pool<C>* find_pool() noexcept
        {
            return static_cast<typed_pool<C>*>(pool_at(component_type_id<C>()));
        }

        template<typename C>
        typed_pool<C>& pool_for()
        {
            const uint32_t type = component_type_id<C>();
            if (type >= m_pools.size())
            {
                m_pools.resize(static_cast<std::size_t>(type) + 1);
            }
            std::unique_ptr<pool_base>& slot = m_pools[type];
            if (slot == nullptr)
            {
                // Made by the binary that named the type first: for an
                // engine type the engine, whose code outlives any module
                // library that adds the first such component to this store.
                slot.reset(static_cast<pool_base*>(detail::make_component_pool(type)));
                if (slot == nullptr)
                {
                    slot = std::make_unique<typed_pool<C>>();
                }
                if constexpr (typed_pool<C>::has_update)
                {
                    insert_ordered(m_update_pools, slot.get());
                }
                if constexpr (typed_pool<C>::has_fixed_update)
                {
                    insert_ordered(m_fixed_pools, slot.get());
                }
            }
            return static_cast<typed_pool<C>&>(*slot);
        }

        // The dispatch order of two pools: declared order, then type name.
        static bool dispatch_less(const pool_base* a, const pool_base* b) noexcept
        {
            if (a->update_order != b->update_order)
            {
                return a->update_order < b->update_order;
            }
            return std::strcmp(a->type_name, b->type_name) < 0;
        }

        static void insert_ordered(std::vector<pool_base*>& pools, pool_base* added)
        {
            pools.insert(std::upper_bound(pools.begin(), pools.end(), added, dispatch_less), added);
        }

        // Runs @p hook on each pool of @p pools, in their order, for the walk
        // stamped @p stamp, as the dispatch stamped @p dispatch.
        void run_dispatch(const std::vector<pool_base*>& pools,
                          uint64_t stamp,
                          uint64_t dispatch,
                          void (pool_base::*hook)(uint64_t, uint64_t))
        {
            const dispatch_scope scope{*this, dispatch};
            // A hook may add a component of a type this store has no pool for
            // yet, which inserts into @p pools; the dispatch walks a copy (in
            // borrowed scratch storage, so a re-entrant dispatch gets its
            // own). A pool created meanwhile holds only components born in
            // this dispatch, which it would skip anyway.
            std::vector<pool_base*> order;
            order.swap(m_dispatch_scratch);
            order.assign(pools.begin(), pools.end());
            for (pool_base* typed : order)
            {
                (typed->*hook)(stamp, dispatch);
            }
            m_dispatch_scratch.swap(order);
        }

        pool_base* pool_at(uint32_t type) const noexcept
        {
            return type < m_pools.size() ? m_pools[type].get() : nullptr;
        }

        // Indexed by component_type_id; null where this store has no pool
        // for the type.
        std::vector<std::unique_ptr<pool_base>> m_pools;
        // The pools of the types that define on_update / on_fixed_update,
        // in dispatch order (see dispatch_less).
        std::vector<pool_base*> m_update_pools;
        std::vector<pool_base*> m_fixed_pools;
        // Reused by dispatch.
        std::vector<pool_base*> m_dispatch_scratch;
        runtime::scene* m_scene{nullptr};
        // The per-type hook dispatch that is running, 0 outside one.
        uint64_t m_dispatch_stamp{0};
    };

    namespace detail
    {
        template<typename C>
        void* new_component_pool()
        {
            return static_cast<component_store::pool_base*>(new component_store::typed_pool<C>());
        }
    } // namespace detail
} // namespace runtime
