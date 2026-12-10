// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file perception.hpp
 * @brief AI perception: what each @ref perception_component sees and
 *        hears, and the noises gameplay makes for them to hear.
 *
 * **Sight.** A seer looks from @c eye_height above its node along the
 * node's forward axis (@c core::math::world_forward in its frame), within
 * @c sight_range and half its @c sight_angle about that axis, at the
 * @ref perceivable_component nodes of every enabled scene (a player in the
 * persistent scene is seen by a guard in a level), each at its
 * @c aim_height. One is seen when a physics raycast from the eye to it, on
 * the seer's @c sight_layers, hits nothing before it but the bodies of the
 * seer's node and the nodes under it (its capsule, a head collider on a
 * child) and of the target's node and the nodes under it (its hitboxes). It
 * looks every @c update_interval seconds of game time (every frame for 0),
 * seers placed at different points in the interval by their node, so seers
 * made together do not all look on one frame.
 *
 * **Hearing.** Gameplay makes a noise (@ref perception_world::emit_noise,
 * Lua's @c perception.noise) at a position, heard within its radius, made
 * by a source node or none: a seer within both the radius and its own
 * @c hearing_range hears it at the next perception update, the nearest
 * such noise when it hears several, and remembers where it was and what
 * made it. The noises wait for that update, at most @ref max_noises of
 * them (the oldest go first), as they do while the game is paused.
 *
 * **Memory.** A target a seer stops seeing, and a noise it heard, are
 * remembered for @c memory_seconds. A target destroyed, or no longer
 * perceivable, is forgotten at once.
 *
 * **The blackboard.** What a seer perceives goes into its node's behaviour
 * tree blackboard (or, on a node with no behaviour tree, its state tree's,
 * runtime/ai/state_tree.hpp), under the keys its settings name: the nearest target it
 * sees (a node; erased when it sees none), where it last saw the target it
 * saw last (a vector; erased when it remembers none), where it heard the
 * noise it remembers and what made it (a vector and a node; erased once
 * forgotten). A key is written only when the seer perceives anew: a look
 * that sees a target (every look while it does), a noise heard (the same
 * noise again included), something forgotten. So a tree may clear one (a
 * search done) and it stays clear until then. So a tree's condition on those keys switches
 * between patrolling, chasing and searching.
 *
 * **Debug drawing.** In tools builds, @ref perception_world::set_debug_draw
 * draws each seer's cone of view (green while it sees a target), its
 * hearing range and its lines of sight to what it sees.
 *
 * Owned by the engine (@c engine::perception, @c engine_services::perception)
 * with the engine's physics, and updated by the @c perception system of the
 * update stage, before the behaviour trees. Main-thread-only.
 */

#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;
    struct perception_component;
    struct scene_manager;

    namespace physics
    {
        struct world;
    }
} // namespace runtime

namespace runtime::ai
{
    /** @brief A noise gameplay made (see the file notes). */
    struct noise
    {
        /** @brief Where it was made, in world space. */
        core::math::dvec3 position{};
        /** @brief How far, in metres, it is heard. */
        float radius{10.0f};
        /** @brief What made it; a seer does not hear its own. */
        node_handle source;
    };

    /** @brief How many noises wait for the next perception update; one more drops the oldest. */
    inline constexpr std::size_t max_noises = 256;

    /** @brief See the file notes. */
    struct ALPHA_API perception_world
    {
        /**
         * @brief Makes a noise at @p position heard within @p radius metres,
         *        made by @p source when non-null, heard at the next update.
         */
        void emit_noise(const core::math::dvec3& position, float radius, node* source = nullptr);

        /** @brief The noises made since the last update, the oldest first. */
        std::span<const noise> noises() const noexcept
        {
            return m_noises;
        }

        /**
         * @brief Updates every perception component of every enabled scene of
         *        @p scenes by @p delta_seconds, against the perceivable nodes
         *        of all of them: hears the noises made since the last update
         *        (then forgets them), looks where it is time to, and writes
         *        the blackboards. @p physics is the world whose raycasts are
         *        the lines of sight; without one nothing blocks sight.
         */
        void update(scene_manager& scenes, const physics::world* physics, float delta_seconds);

        /**
         * @brief Updates one perception component of @p owner against
         *        @p perceivables, as @ref update does for each.
         */
        void update_one(node& owner,
                        perception_component& perception,
                        std::span<node* const> perceivables,
                        const physics::world* physics,
                        float delta_seconds);

        /** @brief Draws the seers' views and hearing in tools builds (see the file notes). */
        void set_debug_draw(bool enabled) noexcept
        {
            m_debug_draw = enabled;
        }

        bool debug_draw() const noexcept
        {
            return m_debug_draw;
        }

    private:
        std::vector<noise> m_noises;
        // Kept between updates for their capacity.
        std::vector<node*> m_perceivables;
        std::vector<const node*> m_ignore;
        bool m_debug_draw{false};
    };
} // namespace runtime::ai
