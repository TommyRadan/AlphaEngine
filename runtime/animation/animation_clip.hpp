// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animation_clip.hpp
 * @brief The animation clip asset: per-joint translation / rotation / scale
 *        tracks and morph-target weights, each a keyframed curve.
 */

#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <core/math/curve.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>

namespace runtime::animation
{
    /**
     * @brief The keyframed channels of one joint. A channel with no keys is
     *        not animated: sampling leaves that part of the pose alone.
     */
    struct joint_track
    {
        // The @ref skeleton joint the track drives.
        std::size_t joint{no_joint};

        core::math::curve<core::math::vec3> translation;
        core::math::curve<core::math::quat> rotation;
        core::math::curve<core::math::vec3> scale;

        // The morph-target weights of the meshes the joint's node draws: one
        // curve per target, in target order, or none when the clip does not
        // animate them.
        std::vector<core::math::curve<float>> weights;
    };

    /**
     * @brief A named, immutable piece of animation over a @ref skeleton,
     *        shared (as a @c shared_ptr<const animation_clip>) by every
     *        animator that plays it.
     *
     * Time is in seconds from the start of the clip (glTF's unit). The
     * clip's @ref duration is its latest key; sampling past it holds the
     * last keys, and looping is the player's business.
     */
    struct ALPHA_API animation_clip
    {
        animation_clip() = default;
        animation_clip(std::string name, std::vector<joint_track> tracks);

        const std::string& name() const noexcept;
        const std::vector<joint_track>& tracks() const noexcept;

        /** @brief The time of the latest key on any channel, in seconds. */
        float duration() const noexcept;

        /** @brief Whether some track of this clip drives @p joint's pose (translation, rotation or scale). */
        bool animates(std::size_t joint) const noexcept;

        /** @brief Whether some track of this clip drives the morph-target weights of @p joint. */
        bool animates_weights(std::size_t joint) const noexcept;

        /**
         * @brief Writes the animated channels' values at @p time into
         *        @p pose (a local pose, index-aligned with the skeleton's
         *        joints).
         *
         * Joints and channels the clip does not animate keep whatever
         * @p pose held — start from the bind pose to get a full pose. A
         * track whose joint lies past the end of @p pose is skipped.
         */
        void sample(float time, std::span<core::math::trs> pose) const;

        /**
         * @brief Writes the morph-target weights the clip gives @p joint at
         *        @p time into @p weights (index-aligned with the targets),
         *        and returns whether it animates them.
         *
         * Targets the clip has no curve for, or that lie past the end of
         * @p weights, keep what @p weights held; nothing changes when the
         * clip does not animate the joint's weights.
         */
        bool sample_weights(float time, std::size_t joint, std::span<float> weights) const;

    private:
        std::string m_name;
        std::vector<joint_track> m_tracks;
        float m_duration{0.0f};
    };

    /**
     * @brief One layer of a blend of morph-target weights: its clip (null for
     *        the bind pose, which drives no weights), where on the clip it
     *        samples, and how much it counts.
     */
    struct weighted_clip_sample
    {
        const animation_clip* clip{nullptr};
        float time{0.0f};
        float weight{0.0f};
    };

    /**
     * @brief Blends the morph-target weights @p layers give @p joint into
     *        @p out, @p count weights, the way an animator blends a pose.
     *
     * Each layer starts from @p rest (a target past its end at 0), takes the
     * weights its clip samples for the joint at its time
     * (@ref animation_clip::sample_weights) and counts by its share of the
     * layers' total weight; a layer whose clip does not drive the joint's
     * weights contributes @p rest. One layer, or layers whose weights sum to
     * nothing, give the last layer's weights whatever its own. With no layer
     * @p out is @p rest.
     */
    ALPHA_API void blend_clip_weights(std::span<const weighted_clip_sample> layers,
                                      std::size_t joint,
                                      std::span<const float> rest,
                                      std::size_t count,
                                      std::vector<float>& out);
} // namespace runtime::animation
