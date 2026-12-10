// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file warping.hpp
 * @brief Animation warping: a pose bent so the character moves at another
 *        speed (stride warping) or in another direction (orientation
 *        warping) than its clips were recorded at, without its feet sliding.
 *
 * An animation graph runs both on its pose when it has
 * @ref runtime::animation::warping_settings; the functions here are what it
 * runs, on a local pose of a skeleton.
 */

#pragma once

#include <cstddef>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>

namespace runtime::animation
{
    /** @brief The joints and axes warping bends, resolved against a skeleton. */
    struct warp_rig
    {
        std::size_t pelvis{no_joint};
        // Each the tip of a two-bone leg.
        std::vector<std::size_t> feet;
        // The joints that turn back as the pelvis turns, the pelvis's descendants.
        std::vector<std::size_t> spine;
        // Unit axes in the skeleton's model space.
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        // How far stride warping may lower the pelvis, in model units.
        float max_drop{0.3f};
    };

    /**
     * @brief The stride's scale for a character moving at @p speed whose
     *        animation moves at @p animated_speed: their ratio within
     *        @p min_scale and @p max_scale, and 1 while either is about
     *        standing still.
     */
    ALPHA_API float stride_scale(float speed, float animated_speed, float min_scale, float max_scale) noexcept;

    /**
     * @brief Orientation warping: turns @p rig's pelvis by @p angle radians
     *        about its up axis, the legs with it, and each of its spine
     *        joints back by an equal share of it, so the joints above the
     *        last of them face as they did. Nothing without a pelvis.
     */
    ALPHA_API void
    warp_orientation(const skeleton& skeleton, std::vector<core::math::trs>& pose, const warp_rig& rig, float angle);

    /**
     * @brief Stride warping: moves each of @p rig's feet so its offset from
     *        the pelvis along the direction of motion (its forward axis
     *        turned by @p direction radians about its up axis) is @p scale
     *        times what it was, lowers the pelvis as far as the feet need to
     *        be within their legs' reach (at most the rig's max_drop), and
     *        places each leg on its foot with the two-bone solver, each foot
     *        keeping its turn in model space. Returns how far the pelvis was
     *        lowered; nothing, and 0, without a pelvis or with a scale of 1.
     */
    ALPHA_API float warp_stride(const skeleton& skeleton,
                                std::vector<core::math::trs>& pose,
                                const warp_rig& rig,
                                float scale,
                                float direction);
} // namespace runtime::animation
