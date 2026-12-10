// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lip_sync.hpp
 * @brief A face's lip sync: the visemes of a spoken line, from its viseme
 *        track (assets/viseme_track.hpp) or, for a line without one,
 *        estimated from its audio, blended with co-articulation smoothing
 *        and posed over the face rig (assets/face_rig.hpp), which an
 *        animator's face layer adds over its expressions
 *        (runtime/animation/face.hpp).
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <assets/face_asset.hpp>
#include <assets/viseme_track.hpp>
#include <core/export.hpp>
#include <runtime/animation/face.hpp>

namespace runtime::animation
{
    /**
     * @brief One face's lip sync: a line playing, its time, and each
     *        viseme's weight easing towards what the line asks for at that
     *        time.
     *
     * A line plays from a track, which says at each time the viseme it
     * shows, looked up a little ahead (@ref k_lead) as a mouth shapes a sound
     * before it is heard, or from its audio's samples, whose level and
     * brightness @c assets::estimate_visemes reads. Its time runs on by the
     * steps @ref advance is handed, or follows the time @ref set_time gives
     * (the voice's place in the mixer). Each viseme's weight rises towards
     * the line's over @ref k_rise seconds and falls over @ref k_fall, so
     * neighbouring sounds blend into one another (co-articulation) and the
     * mouth never snaps. Device-free; the animator owns one.
     */
    class ALPHA_API lip_sync
    {
    public:
        /** @brief How far ahead of the time a track is read, in seconds. */
        static constexpr float k_lead = 0.04f;
        /** @brief How fast a viseme rises and falls: the time constants of its easing, in seconds. */
        static constexpr float k_rise = 0.05f;
        static constexpr float k_fall = 0.08f;

        /** @brief Plays @p track from its start; null stops. */
        void play(std::shared_ptr<const assets::viseme_track> track);

        /**
         * @brief Plays a line without a track from its audio @p samples
         *        (interleaved, of @p channels channels at @p sample_rate
         *        frames a second), which @p owner keeps alive while it plays.
         */
        void play_estimated(std::shared_ptr<const void> owner,
                            std::span<const float> samples,
                            std::uint32_t channels,
                            std::uint32_t sample_rate);

        /** @brief Ends the line: every viseme eases back to rest. */
        void stop();

        /** @brief Has the line follow @p seconds, the place of its audio, from now on. */
        void set_time(float seconds) noexcept;

        /** @brief The line's time, in seconds. */
        float time() const noexcept
        {
            return m_time;
        }

        /** @brief Whether a line plays. */
        bool playing() const noexcept
        {
            return m_track != nullptr || m_owner != nullptr;
        }

        /** @brief Whether a line plays or a viseme still has weight, at the latest step or the one before. */
        bool active() const noexcept;

        /** @brief Moves the line on by @p seconds (unless @ref set_time gives its time) and eases the visemes. */
        void advance(float seconds);

        /** @brief Viseme @p v's weight at the latest step. */
        float weight(assets::viseme v) const noexcept
        {
            return m_weights[static_cast<std::size_t>(v)];
        }

        /**
         * @brief Adds the visemes' poses, by their weights @p alpha of the way
         *        between the step before the latest one and the latest, into
         *        @p shapes: @p face's poses (@c assets::face_asset::viseme_pose),
         *        or the default ones without a face asset.
         */
        void pose(const assets::face_asset* face, float alpha, face_shape_weights& shapes) const;

    private:
        std::shared_ptr<const assets::viseme_track> m_track;
        std::shared_ptr<const void> m_owner;
        std::span<const float> m_samples;
        std::uint32_t m_channels{0};
        std::uint32_t m_sample_rate{0};
        float m_time{0.0f};
        bool m_external_time{false};
        assets::viseme_weights m_weights{};
        assets::viseme_weights m_previous{};
    };

    /**
     * @brief The viseme track (a @c .visemes.json file) at the VFS path
     *        @p path, read and parsed; null, with the reason in @p error,
     *        when it cannot be.
     */
    ALPHA_API std::shared_ptr<const assets::viseme_track> load_viseme_track(const std::string& path,
                                                                            std::string* error = nullptr);
} // namespace runtime::animation
