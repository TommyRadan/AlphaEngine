// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file behavior_component.hpp
 * @brief Component that attaches any number of @ref runtime::behavior
 *        instances to a node.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <runtime/behavior.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    /**
     * @brief Gives a node its @ref behavior instances: the adapter between
     *        the polymorphic behaviours and the scene's component store.
     *
     * A node holds one behaviour component, and the component any number of
     * behaviours, native and scripted alike, in the order they were added
     * (@ref add, @ref runtime::add_behavior). It owns each behaviour on the
     * heap, so its address — and @c this inside its hooks — stays put while
     * the component is relocated within its pool or more behaviours are
     * added, and forwards the hooks the store dispatches to every behaviour,
     * in that order:
     *
     * - @ref on_attach records the owner and, on an effectively active node,
     *   enables them;
     * - @ref on_fixed_update — the scene's per-type fixed update, once per
     *   fixed step, in hierarchy order — runs @ref behavior::on_fixed_update
     *   with the engine clock's fixed step;
     * - @ref on_update — the scene's per-type update, once per rendered
     *   frame, in hierarchy order — runs @ref behavior::on_update with the
     *   engine clock's (scaled) frame delta;
     * - @ref on_active_changed enables or disables them with their node;
     * - @ref on_destroy disables each one if needed, runs its
     *   @ref behavior::on_destroy and deletes it.
     *
     * Both updates run inside the scene's walk, so the two hooks follow the
     * same rule for structural changes (see behavior.hpp).
     * @ref behavior::on_start runs before whichever update reaches the
     * behaviour first. A behaviour added during a walk first runs on the
     * next walk, as a component added then does.
     *
     * The deltas come from the clock of the engine whose scene the node
     * belongs to (@c runtime::services_of); in a scene no engine created
     * both are zero. Move-only; cloned through @ref clone, which copies
     * each behaviour (see there).
     */
    struct ALPHA_API behavior_component
    {
        /** @brief Where the behaviours' hooks run among the component types (see @ref update_order_of). */
        static constexpr int update_order = component_order::behaviors;

        /** @brief Empty component — carries no behaviour. */
        behavior_component() = default;

        /** @brief Takes ownership of @p logic, which is not attached anywhere yet; a null one adds nothing. */
        explicit behavior_component(std::unique_ptr<behavior> logic) noexcept;

        behavior_component(behavior_component&&) noexcept = default;
        behavior_component& operator=(behavior_component&&) noexcept = default;
        behavior_component(const behavior_component&) = delete;
        behavior_component& operator=(const behavior_component&) = delete;
        ~behavior_component() = default;

        /** @brief Attaches every behaviour to @p owner (see the class notes). */
        void on_attach(node& owner);

        /** @brief Runs each behaviour's fixed step (and its start, the first time). */
        void on_fixed_update(node& owner);

        /** @brief Runs each behaviour's frame update (and its start, the first time). */
        void on_update(node& owner);

        /** @brief Enables or disables every behaviour as @p owner becomes (in)active. */
        void on_active_changed(node& owner, bool active);

        /** @brief Disables and destroys every behaviour. */
        void on_destroy();

        /**
         * @brief Adds @p logic, which is not attached anywhere yet, after the
         *        behaviours this component already holds, and attaches it to
         *        @p owner — the node this component is on — enabling it on
         *        an effectively active node. Returns it, or @c nullptr for a
         *        null @p logic.
         *
         * Callable from inside a hook: the behaviour is enabled at once and
         * first updated on the next walk.
         */
        behavior* add(node& owner, std::unique_ptr<behavior> logic);

        /**
         * @brief Puts @p logic, which is not attached anywhere yet, at
         *        @p index among the behaviours this component holds (at the
         *        end past it), attaches it to @p owner and enables it on an
         *        effectively active node, as @ref add does. With @p started
         *        it counts as started already, so its @c on_start does not
         *        run: a behaviour that replaces one which ran it (a game
         *        module library's, rebuilt and reloaded). Returns it, or
         *        @c nullptr for a null @p logic.
         *
         * Not from inside a hook: the behaviours after @p index shift.
         */
        behavior* insert(node& owner, std::size_t index, std::unique_ptr<behavior> logic, bool started = false);

        /**
         * @brief Disables and destroys the behaviour at @p index, as
         *        @ref on_destroy does each one, and drops it; the later ones
         *        move up. No-op past the end.
         *
         * Not from inside a hook: the behaviours after @p index shift.
         */
        void remove(std::size_t index);

        /**
         * @brief A component carrying a copy of each of this one's
         *        behaviours, for @c scene::clone.
         *
         * A behaviour of a registered type is copied through the type
         * registry (a new instance given its reflected fields); any other
         * through @ref behavior::clone. One that cannot be copied either way
         * is left off the copy, with a warning naming it; when none of them
         * can be copied the result is empty, so the store leaves the
         * component off the copy. @p services are those of the scene the
         * copy is made for (null for none): what a behaviour's factory and
         * setters are handed, as in a scene load.
         */
        std::optional<behavior_component> clone(const engine_services* services) const;

        /** @brief Number of behaviours. */
        std::size_t size() const noexcept
        {
            return m_behaviors.size();
        }

        /** @brief The behaviour at @p index, in the order they were added; @c nullptr past the end. */
        behavior* at(std::size_t index) const noexcept
        {
            return index < m_behaviors.size() ? m_behaviors[index].logic.get() : nullptr;
        }

        /** @brief The first behaviour, or @c nullptr for an empty component. */
        behavior* get() const noexcept
        {
            return at(0);
        }

        /** @brief The first behaviour that is a @c B, or @c nullptr if there is none. */
        template<typename B>
        B* get_as() const noexcept
        {
            for (const entry& held : m_behaviors)
            {
                if (B* match = dynamic_cast<B*>(held.logic.get()))
                {
                    return match;
                }
            }
            return nullptr;
        }

    private:
        // A behaviour and the stamp of the hook dispatch it was added
        // during (component_store::dispatch_stamp), 0 outside one: that
        // dispatch skips it.
        struct entry
        {
            std::unique_ptr<behavior> logic;
            uint64_t born{0};
        };

        // The lifecycle state transitions (behavior keeps that state private
        // and befriends this adapter).
        static void enable(behavior& logic);
        static void disable(behavior& logic);
        // True when @p logic is to be updated now — enabled, attached, its
        // node not queued for destruction — starting it the first time.
        static bool begin_update(behavior& logic);

        // Calls @p hook on each behaviour due an update in the dispatch now
        // running on @p owner's store.
        template<typename Hook>
        void update_each(node& owner, Hook hook);

        std::vector<entry> m_behaviors;
    };

    /**
     * @brief Constructs a @c B from @p args and adds it to @p target's
     *        behaviours, after any it already has; returns it, or
     *        @c nullptr when the node has no store to hold the component.
     *
     * Callable from inside a hook, on a node the hook just created included:
     * the behaviour is enabled at once (on an active node) and first updated
     * on the next walk.
     */
    template<typename B, typename... Args>
    B* add_behavior(node& target, Args&&... args)
    {
        static_assert(std::is_base_of_v<behavior, B>, "add_behavior: B must derive from runtime::behavior");
        auto logic = std::make_unique<B>(std::forward<Args>(args)...);
        B* created = logic.get();
        if (behavior_component* holder = target.get_component<behavior_component>())
        {
            return holder->add(target, std::move(logic)) == created ? created : nullptr;
        }
        behavior_component* component = target.add_component(behavior_component{std::move(logic)});
        return component != nullptr && component->get() == created ? created : nullptr;
    }
} // namespace runtime
