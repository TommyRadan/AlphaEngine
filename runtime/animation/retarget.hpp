// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file retarget.hpp
 * @brief Retargeting: one skeleton's poses and clips played on another of
 *        other proportions, joint names and joint axes, through the
 *        humanoid rig both map (assets/humanoid_rig.hpp).
 */

#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>

namespace runtime::animation
{
    /** @brief How a @ref retargeter plays one skeleton's motion on another. */
    struct retarget_settings
    {
        // Turns each leg of the target so its foot goes where the source's
        // foot goes, scaled by the ratio of their hips' heights: a foot the
        // source plants stands still where the target plants it, however
        // the legs' proportions differ. Off, the legs take the source's
        // joint rotations alone, and a planted foot slides by as much as the
        // proportions differ.
        bool plant_feet{true};

        // The fewest samples per second a retargeted clip takes: a span of
        // the source clip longer than one sample between keys is sampled
        // within it as well, so an eased or cubic channel keeps its shape.
        float sample_rate{30.0f};
    };

    /**
     * @brief Plays the poses and clips of a source skeleton on a target
     *        skeleton, both of which map the bones of the humanoid rig that
     *        retargeting needs (@c assets::humanoid_bone_required).
     *
     * **Frames.** Each skeleton's bind pose gives it a frame: up from the
     * middle of its ankles to its hips, right from its left upper leg to its
     * right one, and forward square to both. The rotation from the source's
     * frame onto the target's (@ref alignment) carries every turn across, so
     * two skeletons facing different axes, or with different up axes, play
     * the same motion the same way round. Both bind poses are taken to be the
     * same pose (both standing, arms as each skeleton's own rest has them):
     * what carries across is how far each bone turns from its rest.
     *
     * **Rotations.** Each bone the two rigs share turns in the target's model
     * space by the turn its source bone makes from its bind pose in the
     * source's model space (seen through the alignment). It is the model-space
     * turn, not the joint's local one, so joints whose own axes differ (one
     * rig's bones lying along their local +Y, another's unturned at rest)
     * still bend the same way. A target joint no shared bone names keeps its
     * bind pose against its parent.
     *
     * **Translations.** Every target joint keeps its own bind translation, so
     * its bones keep their lengths, but the hips: they move from their bind
     * position as the source's hips do, scaled by the ratio of the hips'
     * heights above the ankles (@ref scale). A stride, a bob and root motion
     * taken from the hips all scale with the character.
     *
     * **Feet.** With @ref retarget_settings::plant_feet, each leg is then
     * turned by two-bone IK (@ref solve_two_bone) so its ankle reaches where
     * the source's ankle goes, moved from the target's bind ankle by the
     * source ankle's movement from its own, scaled the same way, the knee
     * bending the way the source's knee points; the foot keeps the turn the
     * rotations gave it. So a foot the source plants stays planted on the
     * target, at the target's own stance width, and moves with the root
     * motion as the source's does. An ankle the target's leg cannot reach is
     * reached towards as far as the leg stretches.
     */
    class ALPHA_API retargeter
    {
    public:
        /**
         * @brief A retargeter from @p source onto @p target, or
         *        @c std::nullopt with the reason in @p error: a null
         *        skeleton, a bone retargeting needs that either rig leaves
         *        out, hips not above the ankles or legs with no width between
         *        them in either bind pose, or, with
         *        @ref retarget_settings::plant_feet, a target leg whose foot,
         *        lower leg and upper leg are not each the parent of the one
         *        before.
         */
        static std::optional<retargeter> create(std::shared_ptr<const skeleton> source,
                                                std::shared_ptr<const skeleton> target,
                                                const retarget_settings& settings,
                                                std::string& error);

        const std::shared_ptr<const skeleton>& source() const noexcept;
        const std::shared_ptr<const skeleton>& target() const noexcept;
        const retarget_settings& settings() const noexcept;

        /** @brief The ratio of the target's hips' height above its ankles to the source's, in the bind poses. */
        float scale() const noexcept;

        /** @brief The turn from the source's frame onto the target's (model space to model space). */
        const core::math::quat& alignment() const noexcept;

        /**
         * @brief Writes the target pose that stands for the source's local
         *        @p source_pose (index-aligned with the source's joints, a
         *        joint past its end at its bind pose) into @p target_pose,
         *        resized to the target's joints.
         */
        void retarget_pose(std::span<const core::math::trs> source_pose,
                           std::vector<core::math::trs>& target_pose) const;

        /**
         * @brief @p clip, authored on the source, as a clip over the target
         *        of the same name, duration and events.
         *
         * Its poses are retargeted (@ref retarget_pose) at every key of the
         * source clip and at least @ref retarget_settings::sample_rate times
         * a second, and kept as linear curves: a rotation for each target
         * joint a shared bone names, and the hips' translation. Morph-target
         * weights are left out, since the target's meshes are its own.
         */
        std::shared_ptr<const animation_clip> retarget(const animation_clip& clip) const;

    private:
        retargeter() = default;

        // One bone both rigs map: its joint in each skeleton, and its
        // model-space rotation in each bind pose.
        struct bone_pair
        {
            std::size_t source{no_joint};
            std::size_t target{no_joint};
            core::math::quat source_bind{};
            core::math::quat target_bind{};
        };

        // One leg: its three joints in each skeleton, and the ankle's bind
        // position in each.
        struct leg
        {
            std::size_t source_upper{no_joint};
            std::size_t source_lower{no_joint};
            std::size_t source_foot{no_joint};
            std::size_t target_upper{no_joint};
            std::size_t target_lower{no_joint};
            std::size_t target_foot{no_joint};
            core::math::vec3 source_ankle{0.0f, 0.0f, 0.0f};
            core::math::vec3 target_ankle{0.0f, 0.0f, 0.0f};
        };

        std::shared_ptr<const skeleton> m_source;
        std::shared_ptr<const skeleton> m_target;
        retarget_settings m_settings;
        float m_scale{1.0f};
        core::math::quat m_alignment{};

        std::vector<bone_pair> m_bones;
        std::array<leg, 2> m_legs{};

        // The target's forward in its bind pose, which a straight leg's knee
        // bends towards.
        core::math::vec3 m_target_forward{1.0f, 0.0f, 0.0f};

        // The hips: their joints, and their model-space positions at bind.
        std::size_t m_source_hips{no_joint};
        std::size_t m_target_hips{no_joint};
        core::math::vec3 m_source_hips_bind{0.0f, 0.0f, 0.0f};
        core::math::vec3 m_target_hips_bind{0.0f, 0.0f, 0.0f};

        // The target's joints with every parent ahead of its children, and
        // per target joint the index into m_bones of the bone it is, or
        // no_joint.
        std::vector<std::size_t> m_target_order;
        std::vector<std::size_t> m_target_bone;
    };
} // namespace runtime::animation
