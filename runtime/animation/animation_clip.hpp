// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animation_clip.hpp
 * @brief The animation clip asset: per-joint translation / rotation / scale
 *        tracks and morph-target weights, each a keyframed curve, and the
 *        named moments (footsteps, hits) that fire as playback crosses them.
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
     * @brief A named moment of a clip, a footstep or a hit, that fires each
     *        time playback crosses it (@ref animation_clip::collect_events).
     */
    struct clip_event
    {
        // Seconds from the start of the clip.
        float time{0.0f};
        std::string name;

        // What the event carries for its listeners (which foot, a surface,
        // an amount); may be empty.
        std::string data;
    };

    struct animation_clip;

    /**
     * @brief An event a clip crossed during a step of playback: the event,
     *        the clip it belongs to, how much the playback that crossed it
     *        counts in the pose, and on which graph layer it fired.
     *
     * The pointers stay valid for as long as the clip lives (an animator
     * holds its clips for its own lifetime).
     */
    struct fired_clip_event
    {
        const clip_event* event{nullptr};
        const animation_clip* clip{nullptr};

        // The share of the pose the playback that crossed the event carries:
        // for an animator's clip layers, the layer's share of their total
        // weight; for a graph, the state's share of its layer times the
        // layer's weight.
        float weight{0.0f};

        // The graph layer the event fired on, or static_cast<size_t>(-1)
        // (no_graph_index) for an animator's own clip layers.
        std::size_t layer{static_cast<std::size_t>(-1)};
    };

    /**
     * @brief The most passes over a looping clip one step's events are
     *        gathered for (@ref animation_clip::collect_events): a step that
     *        spans more fires only the latest ones.
     */
    inline constexpr int max_event_passes = 64;

    /**
     * @brief A named, immutable piece of animation over a @ref skeleton,
     *        shared (as a @c shared_ptr<const animation_clip>) by every
     *        animator that plays it.
     *
     * Time is in seconds from the start of the clip (glTF's unit). The
     * clip's @ref duration is its latest key; sampling past it holds the
     * last keys, and looping is the player's business. Its @ref events are
     * kept in time order, each within 0 and the duration.
     */
    struct ALPHA_API animation_clip
    {
        animation_clip() = default;

        /**
         * @brief A clip of @p tracks with @p events, sorted by time (stably,
         *        so events at one time keep their order) and clamped to the
         *        clip's duration.
         */
        animation_clip(std::string name, std::vector<joint_track> tracks, std::vector<clip_event> events = {});

        const std::string& name() const noexcept;
        const std::vector<joint_track>& tracks() const noexcept;

        /** @brief The clip's events, in time order. */
        const std::vector<clip_event>& events() const noexcept;

        /**
         * @brief Appends each event the playhead crosses moving from @p from
         *        to @p to (seconds) to @p out, in the order it crosses them.
         *
         * Moving forwards, an event at @c t fires when @c from <= t < to, so
         * a clip started at 0 fires its events at 0 on its first step; moving
         * backwards, when @c to < t <= from. On a looping clip (@p loop) the
         * times are unwrapped, so the span may cover several passes: an event
         * fires once per pass that crosses it (an event at the duration is
         * the one at 0 of the next pass), for the latest
         * @ref max_event_passes passes at most. A clip played once also
         * fires an event at its end when @p to reaches it (at 0, played
         * backwards); times outside the clip are clamped to it. Nothing fires
         * when @p from equals @p to or the clip has no duration.
         */
        void collect_events(double from, double to, bool loop, std::vector<const clip_event*>& out) const;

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
        std::vector<clip_event> m_events;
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
