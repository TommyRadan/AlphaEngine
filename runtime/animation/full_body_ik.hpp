// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file full_body_ik.hpp
 * @brief Full-body inverse kinematics: effectors on any joints, solved
 *        together over the whole skeleton, the pelvis and the spine giving
 *        way by their stiffness while every bone keeps its length and every
 *        limited joint stays within its limits.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <alpha/config.hpp>
#include <core/export.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>

namespace assets
{
    struct ragdoll;
} // namespace assets

namespace runtime::animation
{
    /** @brief How a @ref joint_limit holds a joint. */
    enum class joint_limit_kind : uint8_t
    {
        // Free.
        none,
        // Swings within an elliptic cone about the frame's second and third
        // axes and twists within limits about its first, as a shoulder does.
        cone,
        // Turns about the frame's first axis alone, within limits, as a knee does.
        hinge,
    };

    /**
     * @brief How far a joint may turn from its bind pose: the turn of its
     *        local rotation from its bind pose's, seen in @ref frame (a
     *        rotation in the joint's local frame at its bind pose whose first
     *        axis is the twist or hinge axis), is held to the limits, as a
     *        ragdoll's joint holds it (assets/ragdoll.hpp).
     */
    struct joint_limit
    {
        joint_limit_kind kind{joint_limit_kind::none};
        core::math::quat frame{};
        // cone: the largest swing about the frame's second and third axes, in radians.
        float swing_y{core::math::pi};
        float swing_z{core::math::pi};
        // cone: the twist about the first axis; hinge: the turn about it. Radians.
        float min_angle{-core::math::pi};
        float max_angle{core::math::pi};
    };

    /**
     * @brief The local rotation @p local of a joint whose bind pose's local
     *        rotation is @p bind, held within @p limit: its swing scaled
     *        back onto the cone's edge and its twist (or a hinge's turn)
     *        clamped; a hinge drops the swing. @p local itself when it is
     *        within them.
     */
    ALPHA_API core::math::quat
    clamp_to_limit(const joint_limit& limit, const core::math::quat& bind, const core::math::quat& local) noexcept;

    /**
     * @brief A joint the full-body solve moves to a target in the skeleton's
     *        model space, and, with @ref has_rotation, turns to a target
     *        rotation, by @ref weight (0..1, 0 leaving it out).
     *
     * With an @ref offset, the point at that offset in the joint's own frame
     * (a hand at the end of a forearm that is the skeleton's last joint)
     * reaches the target, the joint turned to point it there.
     */
    struct full_body_effector
    {
        std::size_t joint{no_joint};
        core::math::vec3 offset{0.0f, 0.0f, 0.0f};
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        bool has_rotation{false};
        core::math::quat rotation{};
        float weight{1.0f};
    };

    /**
     * @brief What a full-body solve keeps to besides its effectors: the
     *        joint it may move as well as turn, how many passes it makes, and
     *        per joint (index-aligned with the skeleton, shorter vectors
     *        leaving the joints past their end at the defaults) its stiffness
     *        and its limit.
     */
    struct full_body_settings
    {
        // The joint the solve may move (the pelvis); the chains from the
        // effectors stop there. None: each chain runs up to the skeleton's
        // top joint, which stays where it is.
        std::size_t root{no_joint};
        int iterations{12};
        // How much of its turn towards the effectors a joint takes each pass:
        // 0 (the default) all of it, 1 none, staying as the pose has it; the
        // root moves by the same share. The pull of the effectors passes
        // through a stiff joint to the joints above it all the same, so a
        // stiff spine leaves the reach to the arms and the pelvis.
        std::vector<float> stiffness;
        std::vector<joint_limit> limits;
    };

    /**
     * @brief Solves @p effectors over @p pose (a local pose) together.
     *
     * Position-based, over the joints on the chains from each effector up
     * to the settings' root: each pass first pulls each effector's joint by
     * its weight from where the pose had it towards its target and, from the
     * effectors up, places each joint on the chain at its bone's length from
     * the joints below it (the average of what its chains ask, by the
     * weights of the effectors under each, and a stiff joint, by its
     * stiffness, where it would follow them were its bones rigid, so their
     * pull reaches the joints above it); then places the chains down
     * again from the root (moved by the share its stiffness leaves), each
     * joint at its bone's length from its parent; then turns each joint on
     * the chains, from the root down, by the share of the turn its
     * stiffness leaves towards pointing its bones at the joints so placed,
     * holding each to its limit. After the passes it turns
     * each effector with a rotation towards it by its weight. Only
     * rotations change, and the root's translation, so every bone keeps its
     * length; a fixed number of passes makes the same inputs give the same
     * pose. Joints off the chains keep their local pose. False, and
     * @p pose untouched, when no effector has a weight above 0 and a joint
     * of the skeleton.
     */
    ALPHA_API bool solve_full_body(const skeleton& skeleton,
                                   std::vector<core::math::trs>& pose,
                                   std::span<const full_body_effector> effectors,
                                   const full_body_settings& settings);

#if ALPHA_WITH_PHYSICS
    /**
     * @brief The limits a ragdoll asset's parts give the joints they name
     *        in @p skeleton (index-aligned with its joints): a cone or hinge
     *        in the frame of the part's constraint, the part with no
     *        ancestor part left free, as are joints with no part.
     */
    ALPHA_API std::vector<joint_limit> joint_limits_from_ragdoll(const skeleton& skeleton,
                                                                 const assets::ragdoll& ragdoll);
#endif
} // namespace runtime::animation
