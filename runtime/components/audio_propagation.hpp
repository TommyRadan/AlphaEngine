// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_propagation.hpp
 * @brief Sound travelling from a spatial source in one room to the listener
 *        in another through the open portals between them
 *        (runtime/components/audio_room_component.hpp): the shortest path,
 *        where it seems to come from, how far it travels and how its bends
 *        muffle it, as plain functions, and the engine's system that places
 *        and shapes each source by it.
 */

#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct audio;
} // namespace core

namespace runtime
{
    struct scene_manager;

    /** @brief A room as the path search sees it: its node's world matrix and its box's half extents. */
    struct propagation_room
    {
        core::math::dmat4 world{};
        core::math::vec3 half_extents{};
    };

    /**
     * @brief A portal as the path search sees it: its centre, its facing
     *        (@c normal), the unit axes across and up its rectangle and their
     *        half lengths, how open it is, and the rooms in front of and behind
     *        it (-1 for none).
     */
    struct propagation_portal
    {
        core::math::dvec3 center{};
        core::math::vec3 normal{1.0f, 0.0f, 0.0f};
        core::math::vec3 across{0.0f, 1.0f, 0.0f};
        core::math::vec3 up{0.0f, 0.0f, 1.0f};
        float half_width{0.5f};
        float half_height{1.0f};
        float open{1.0f};
        int front{-1};
        int back{-1};
    };

    /** @brief The way a sound takes from a source to the listener through portals. */
    struct propagation_path
    {
        bool found{false};
        /** @brief Where it passes each portal, from the source's side to the listener's. */
        std::vector<core::math::dvec3> points;
        /** @brief How far it travels, in metres. */
        double length{0.0};
        /** @brief The product of the portals' open amounts. */
        float gain{1.0f};
        /** @brief The low-pass cutoff, in Hz, its bends give (@ref k_bend_octaves_per_radian). */
        float cutoff{20000.0f};
        /** @brief Where it seems to come from: its point on the portal nearest the listener's side. */
        core::math::dvec3 apparent{};
        /**
         * @brief Where a voice plays it: from the listener towards @ref apparent,
         *        at the path's length, so its distance curve takes the whole
         *        way and its direction the portal's.
         */
        core::math::dvec3 placed{};
    };

    /** @brief The octaves a path's cutoff falls by for each radian its bends turn, from open, down to 250 Hz. */
    inline constexpr float k_bend_octaves_per_radian = 1.25f;

    /** @brief The most portals a path passes through. */
    inline constexpr std::size_t k_max_propagation_portals = 4;

    /** @brief Whether @p point lies in @p room's box. */
    ALPHA_API bool room_contains(const propagation_room& room, const core::math::dvec3& point) noexcept;

    /** @brief The smallest of @p rooms that holds @p point, by index; -1 for none. */
    ALPHA_API int room_at(std::span<const propagation_room> rooms, const core::math::dvec3& point) noexcept;

    /** @brief Sets each portal's rooms: the one holding the point half a metre in front of it, and behind it. */
    ALPHA_API void join_portals(std::span<const propagation_room> rooms,
                                std::span<propagation_portal> portals) noexcept;

    /**
     * @brief The shortest way from @p source in room @p source_room to
     *        @p listener in room @p listener_room through @p portals that are
     *        open, at most @p max_portals of them: each passed at the point of
     *        its rectangle nearest the straight line between its neighbours,
     *        so the way hugs the openings' edges. Not found in one room, or in
     *        none, or with no way through.
     */
    ALPHA_API propagation_path find_propagation_path(std::span<const propagation_room> rooms,
                                                     std::span<const propagation_portal> portals,
                                                     const core::math::dvec3& source,
                                                     int source_room,
                                                     const core::math::dvec3& listener,
                                                     int listener_room,
                                                     std::size_t max_portals = k_max_propagation_portals);

    /**
     * @brief The engine's sound propagation: for every playing spatial audio
     *        source of @p scenes in another room than @p mixer's active
     *        listener, finds its path through the portals and blends it with
     *        the direct way through the wall, the louder winning: the direct
     *        way muffled by the source's occlusion (the rays', when
     *        @p rays_occlude, else fully, as walls between rooms are), the
     *        path attenuated by its length, scaled by its portals' openness
     *        and low-passed by its bends. The source plays from between the
     *        two by that blend, eased over a fifth of a second of
     *        @p delta_seconds, so a closing door fades the sound rather than
     *        cutting it; a source in the listener's room, or in none, plays
     *        as it is. Tools builds draw the rooms, the portals and each path.
     */
    ALPHA_API void
    update_sound_propagation(scene_manager& scenes, const core::audio& mixer, bool rays_occlude, float delta_seconds);
} // namespace runtime
