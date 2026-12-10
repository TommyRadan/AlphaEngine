// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file smart_objects.hpp
 * @brief The smart objects subsystem: finds the free slots of the smart
 *        objects (runtime/components/smart_object_component.hpp) that offer
 *        an action, and claims, uses and releases them for their users.
 *
 * **Finding.** @ref smart_objects::find looks over the enabled scenes for
 * slots that offer the action asked for and carry every tag asked for,
 * between their own tags and their object's, within a radius of a point,
 * the nearest first. A slot is offered while its node and its object's are
 * effectively active, its object is enabled, nobody holds a claim on it
 * and its object's cooldown since its last release has run out.
 *
 * **Claiming.** @ref smart_objects::claim gives a user a slot until it is
 * released (@ref smart_objects::release, or @ref smart_objects::release_all
 * for a user), or until the user, the slot or its object is destroyed (a
 * streamed cell unloading with it), which @ref smart_objects::update finds;
 * a slot holds one claim at a time. @ref smart_objects::use marks the
 * claimed slot in use.
 *
 * **Events.** Each claim, use and release is emitted at once on the event
 * bus as a @ref smart_object_event, which C++ subscribes to and the Lua
 * scripts on the object's node hear as their @c on_smart_object_use(kind,
 * user, slot, action) hook: @c "claimed", @c "used", @c "released", in that
 * order for a claim that is used. A release the update finds names the
 * nodes still there.
 *
 * **Using.** The built-in task @c use_smart_object
 * (runtime/ai/behavior_tree.hpp), which behaviour trees and state trees run,
 * claims a slot, walks there, faces the slot's way and plays the slot's
 * enter, loop and exit animation (see @ref make_use_smart_object_task).
 *
 * **Debug drawing.** In tools builds, with @ref smart_objects::set_debug_draw
 * on, each slot is drawn every update: an arrow the way its user faces,
 * green while offered, red with a line to its user while claimed, grey
 * otherwise.
 *
 * Owned by the engine (@c engine::smart_objects,
 * @c engine_services::smart_objects), updated by its @c smart_objects
 * system after the state trees, on game time. Main-thread-only, as the
 * scenes are.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>

namespace core
{
    struct event_bus;
} // namespace core

namespace runtime
{
    struct node;
    struct scene;
    struct scene_manager;
} // namespace runtime

namespace runtime::ai
{
    struct task;

    /** @brief What happened to a slot (see the file notes). */
    enum class smart_object_event_kind : std::uint8_t
    {
        claimed,
        used,
        released,
    };

    /** @brief The name of @p kind: @c claimed, @c used or @c released. */
    ALPHA_API std::string_view smart_object_event_name(smart_object_event_kind kind) noexcept;

    /** @brief A claim on a slot, 0 for none. */
    using smart_object_claim = std::uint64_t;

    /** @brief Emitted on the event bus for each claim, use and release (see the file notes). */
    struct smart_object_event
    {
        smart_object_event_kind kind{smart_object_event_kind::claimed};
        smart_object_claim claim{0};
        /** @brief The smart object's node; @c nullptr once gone. */
        node* object{nullptr};
        /** @brief The slot's node; @c nullptr once gone. */
        node* slot{nullptr};
        /** @brief The user's node; @c nullptr once gone. */
        node* user{nullptr};
        /** @brief The action the slot was claimed for; empty when the claim named none. */
        std::string_view action;
    };

    /** @brief What @ref smart_objects::find looks for. */
    struct smart_object_filter
    {
        /** @brief The action a slot must offer; empty for any. */
        std::string action;
        /** @brief The tags a slot must carry, between its own and its object's. */
        std::vector<std::string> tags;
        /** @brief Where the search is centred. */
        core::math::dvec3 center{};
        /** @brief How far from @ref center a slot may lie, in metres; 0 for any distance. */
        float radius{0.0f};
        /** @brief The most slots it answers; 0 for all. */
        std::size_t max_results{0};
    };

    /** @brief A slot @ref smart_objects::find answers. */
    struct smart_object_slot_ref
    {
        node_handle object;
        node_handle slot;
        /** @brief Where its user stands. */
        core::math::dvec3 position{};
        /** @brief The way its user faces, across the ground. */
        core::math::vec3 forward{1.0f, 0.0f, 0.0f};
        /** @brief How far it lies from the search's centre. */
        double distance{0.0};
    };

    /** @brief See the file notes. */
    struct ALPHA_API smart_objects
    {
        smart_objects();
        ~smart_objects();

        smart_objects(const smart_objects&) = delete;
        smart_objects& operator=(const smart_objects&) = delete;
        smart_objects(smart_objects&&) = delete;
        smart_objects& operator=(smart_objects&&) = delete;

        /** @brief The scenes it searches; @c nullptr for none. */
        void set_scenes(scene_manager* scenes) noexcept;

        /** @brief The bus it emits its events on; @c nullptr for none. */
        void set_event_bus(core::event_bus* events) noexcept;

        /** @brief The offered slots @p filter asks for, the nearest first (see the file notes). */
        std::vector<smart_object_slot_ref> find(const smart_object_filter& filter) const;

        /** @brief The offered slots of @p within's scene alone, as @ref find. */
        std::vector<smart_object_slot_ref> find_in(scene& within, const smart_object_filter& filter) const;

        /** @brief Whether @p slot, a slot's node, is offered (see the file notes). */
        bool offered(const node& slot) const;

        /**
         * @brief Claims @p slot for @p user, for @p action (empty for any it
         *        offers); 0 when the slot is not offered, does not offer the
         *        action or is no slot.
         */
        smart_object_claim claim(node& slot, node& user, std::string_view action = {});

        /** @brief Marks @p claim's slot in use; false when the claim is not held. */
        bool use(smart_object_claim claim);

        /** @brief Releases @p claim, starting its object's cooldown; false when the claim is not held. */
        bool release(smart_object_claim claim);

        /** @brief Releases every claim @p user holds; how many. */
        std::size_t release_all(const node& user);

        /** @brief The claim held on @p slot, or 0. */
        smart_object_claim claim_on(const node& slot) const;

        /** @brief The user holding @p claim, or @c nullptr. */
        node* user_of(smart_object_claim claim) const;

        /** @brief The slot @p claim holds, or @c nullptr. */
        node* slot_of(smart_object_claim claim) const;

        /** @brief Whether @p claim's slot is in use. */
        bool in_use(smart_object_claim claim) const;

        /** @brief The claims held. */
        std::size_t claims() const noexcept;

        /**
         * @brief Advances its clock by @p delta_seconds, releases the claims
         *        whose user, slot or object is gone and, in tools builds,
         *        draws the slots.
         */
        void update(float delta_seconds);

        /** @brief Draws the slots in tools builds (see the file notes). */
        void set_debug_draw(bool enabled) noexcept;

        bool debug_draw() const noexcept;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };

    /** @brief The smart object @p slot belongs to: the nearest node at or above it with one; @c nullptr for none. */
    ALPHA_API node* smart_object_of(node& slot) noexcept;

    /**
     * @brief The behaviour tree task @c use_smart_object (see the file
     *        notes): claims a slot — the node its @c key argument names on the
     *        blackboard when it is given, else the nearest offered slot of the
     *        @c action argument carrying the @c tags argument's tags
     *        (comma-separated) within its @c radius (20 m by default) — walks
     *        there with the node's @c nav_agent (or, without one, puts the
     *        node there), turns it to the slot's way, marks the slot used and
     *        plays the slot's enter animation, then its loop for the
     *        @c duration argument's seconds (until stopped for 0), then its
     *        exit, and releases the slot, succeeding. An animation names a
     *        trigger of the animator's graph, fired at once, or else one of
     *        its clips, played to its end (the loop looped). It fails when no
     *        slot can be claimed or the walk fails, and stopping it releases
     *        the slot.
     */
    ALPHA_API std::unique_ptr<task> make_use_smart_object_task();
} // namespace runtime::ai
