// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ik.hpp
 * @brief Inverse kinematics on a skeleton's local pose: two-bone chains,
 *        look-at / aim and FABRIK chains, each turning joints so a joint
 *        reaches or faces a target in the skeleton's model space.
 */

#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>

namespace runtime::animation
{
    /**
     * @brief Every joint's model-space transform under the local @p pose
     *        (index-aligned with the skeleton's joints, a joint past its end
     *        at its bind pose): its own composed with its ancestors', the
     *        scale taken as uniform where it meets a rotation.
     */
    ALPHA_API void
    model_pose(const skeleton& skeleton, std::span<const core::math::trs> pose, std::vector<core::math::trs>& out);

    /** @brief The shortest turn that takes the direction @p from onto @p to (identity for a zero vector). */
    ALPHA_API core::math::quat rotation_between(const core::math::vec3& from, const core::math::vec3& to);

    /**
     * @brief Turns the two joints above @p tip (its parent, the middle of the
     *        chain, and their parent, its root) so that @p tip reaches
     *        @p target, or reaches towards it as far as the chain stretches.
     *
     * The chain bends towards @p bend (a model-space direction, such as the
     * way a knee points) when given, else the way the middle joint already
     * bends. Only rotations change, blended from the pose by @p weight
     * (0..1). False, and @p pose untouched, when @p tip has no two joints
     * above it or a bone has no length.
     */
    ALPHA_API bool solve_two_bone(const skeleton& skeleton,
                                  std::vector<core::math::trs>& pose,
                                  std::size_t tip,
                                  const core::math::vec3& target,
                                  const core::math::vec3* bend,
                                  float weight);

    /**
     * @brief Turns @p joint so its local @p forward axis points at
     *        @p target, by at most @p max_angle radians from the pose,
     *        blended by @p weight. False for an unknown joint or a target at
     *        the joint.
     */
    ALPHA_API bool solve_look_at(const skeleton& skeleton,
                                 std::vector<core::math::trs>& pose,
                                 std::size_t joint,
                                 const core::math::vec3& target,
                                 const core::math::vec3& forward,
                                 float max_angle,
                                 float weight);

    /**
     * @brief Turns the chain from @p root down to @p tip (FABRIK: forward and
     *        backward reaching, @p iterations passes at most, stopping
     *        within @p tolerance) so @p tip reaches @p target, or points
     *        straight at it when it is out of reach, blended by @p weight.
     *        False when @p root is not above @p tip or a bone has no length.
     */
    ALPHA_API bool solve_fabrik(const skeleton& skeleton,
                                std::vector<core::math::trs>& pose,
                                std::size_t root,
                                std::size_t tip,
                                const core::math::vec3& target,
                                int iterations,
                                float tolerance,
                                float weight);
} // namespace runtime::animation
