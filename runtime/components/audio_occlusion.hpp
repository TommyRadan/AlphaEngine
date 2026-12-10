// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_occlusion.hpp
 * @brief How far the bodies between the listener and a spatial audio source
 *        block it, from physics raycasts, and the engine's system that
 *        muffles each source by it.
 */

#pragma once

#include <cstdint>
#include <span>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct audio;
} // namespace core

namespace runtime
{
    struct node;
    struct scene_manager;

    namespace physics
    {
        struct world;
    } // namespace physics

    /**
     * @brief The share of five rays from @p listener to @p source that a body
     *        blocks: the direct ray, and four aimed @p radius off the source
     *        across the line between them, so a wall covering part of the
     *        source blocks it partly.
     *
     * A ray is blocked by a body on one of the @p layers (triggers left out)
     * that it meets before reaching its end; the bodies of the nodes in
     * @p ignore — the listener's and the source's own, and their parents' —
     * block none. 0 for a source at the listener.
     */
    ALPHA_API float occlusion_amount(const physics::world& world,
                                     const core::math::dvec3& listener,
                                     const core::math::dvec3& source,
                                     float radius,
                                     std::uint32_t layers,
                                     std::span<const node* const> ignore);

    /**
     * @brief The engine's audio occlusion: eases every spatial audio source
     *        of @p scenes towards how far @p world's bodies block it from the
     *        active listener of @p mixer, by @p delta_seconds of real time,
     *        and hands its voice the gain and cutoff that gives. A source that
     *        leaves occlusion off, or with no active listener, eases open.
     */
    ALPHA_API void update_audio_occlusion(scene_manager& scenes,
                                          const physics::world& world,
                                          const core::audio& mixer,
                                          float delta_seconds);
} // namespace runtime
