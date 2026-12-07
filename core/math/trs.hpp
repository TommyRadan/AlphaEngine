// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file trs.hpp
 * @brief A decomposed affine pose: translation, rotation and scale.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>

namespace core::math
{
    /**
     * @brief A local pose held as its three parts rather than as a matrix,
     *        so two poses can be blended part by part.
     *
     * The matrix it stands for is @c translate(translation) *
     * to_mat4(rotation) * scale(scale) — scale first, then rotation, then
     * translation — the order @c core::transform composes and glTF node
     * poses are authored in. A skeleton joint's bind pose and every sampled
     * animation pose are @c trs values.
     */
    struct trs
    {
        vec3 translation{0.0f, 0.0f, 0.0f};
        quat rotation{};
        vec3 scale{1.0f, 1.0f, 1.0f};
    };

    /**
     * @brief Blends two poses: translation and scale linearly, rotation by
     *        @ref slerp along the shortest arc. @p t = 0 gives @p a, 1 gives
     *        @p b.
     */
    ALPHA_API trs lerp(const trs& a, const trs& b, float t) noexcept;

    /** @brief The matrix @c T * R * S the pose stands for. */
    ALPHA_API mat4 to_mat4(const trs& pose) noexcept;

    /**
     * @brief The pose @p matrix stands for: its translation, the rotation
     *        of its axes and their lengths as the scale, the inverse of
     *        @ref to_mat4 for a matrix it made.
     *
     * A mirroring matrix has its reflection folded into a negative X scale,
     * so the rotation stays a proper one. A matrix that is not a
     * translation, a rotation and a scale along its own axes (one sheared,
     * or with an axis collapsed to nothing) gives its translation and its
     * axes' lengths, with the rotation of its orthonormalised axes, or none
     * when an axis collapsed.
     */
    ALPHA_API trs to_trs(const mat4& matrix) noexcept;
} // namespace core::math
