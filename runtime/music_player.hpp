// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file music_player.hpp
 * @brief Plays interactive music (assets/music.hpp) on the mixer's music bus:
 *        segments of stems in lock step, state changes and stingers on a
 *        beat or a bar, and the beats and bars as events.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <core/audio/audio_types.hpp>
#include <core/export.hpp>

namespace core
{
    struct audio;
    struct audio_clip;
    struct event_bus;
} // namespace core

namespace assets
{
    struct music;
    struct music_segment;
    struct music_stem;
} // namespace assets

namespace runtime
{
    /**
     * @brief A beat of the playing music, emitted on the event bus as the mix
     *        reaches it (the scripts hear it as @c "music_beat", with a table of
     *        @c state, @c bar, @c beat and @c frame).
     */
    struct music_beat
    {
        /** @brief The state whose segment the beat is of (a transition segment counts as the state it leads to). */
        std::string state;
        /** @brief The bar of the segment, from 1, and the beat of the bar, from 1. */
        std::uint32_t bar{1};
        std::uint32_t beat{1};
        /** @brief The mix frame the beat lands on (@c core::audio::mix_frame). */
        std::uint64_t frame{0};
    };

    /** @brief The first beat of a bar (@c "music_bar" to the scripts), emitted right before its @ref music_beat. */
    struct music_bar
    {
        std::string state;
        std::uint32_t bar{1};
        std::uint64_t frame{0};
    };

    /**
     * @brief Plays one piece of interactive music at a time on the mixer's
     *        music bus, scheduled on the mix's clock (@c core::audio::mix_frame)
     *        so that stems play in lock step and changes land on the grid.
     *
     * Every segment's stems start on the same mix frame (its pickup before
     * its first downbeat), and the next segment of the state, or the same one
     * again, is scheduled for the frame the last ends on, a lookahead
     * (@ref set_lookahead) before the mix gets there, while the last one's
     * tail plays on. @ref set_state finds the transition the music names
     * (else one on the next bar with no fades) and its boundary on the grid
     * of the segment playing then, at least the lookahead ahead: the
     * segments starting after it are taken back, the ones playing across it
     * fade out from it (or end on it), and the new state, or a transition
     * segment first, starts on it, fading in. A stem following a parameter
     * (@ref set_parameter) is turned up and down within its range;
     * @ref play_stinger plays a stinger on the next beat or bar. The
     * player emits @ref music_bar and @ref music_beat on the event bus for
     * each beat the mix has reached since the last @ref update. Main thread
     * only; the engine owns one (@c engine_services::music) and updates it
     * every frame in the audio stage, before the mixer.
     */
    class ALPHA_API music_player
    {
    public:
        /** @brief Maps a reference to a music file or a clip (a VFS path, or a GUID) to the VFS path read. */
        using reference_resolver = std::function<std::string(const std::string& reference)>;
        /** @brief Loads the clip of a resolved path; the mixer's @c load_clip unless given. */
        using clip_loader = std::function<std::shared_ptr<core::audio_clip>(const std::string& path)>;

        /** @brief The frames ahead of the mix a change is scheduled at least, until @ref set_lookahead: 0.1 s. */
        static constexpr std::uint64_t k_default_lookahead = 4800;

        /**
         * @param events  Where the beats and bars go; null for nowhere.
         * @param resolve Maps references to paths; unset, a reference is read as a path.
         * @param load    Loads clips; unset, through @p mixer.
         */
        music_player(core::audio& mixer,
                     core::event_bus* events,
                     reference_resolver resolve = {},
                     clip_loader load = {});
        ~music_player();

        music_player(const music_player&) = delete;
        music_player& operator=(const music_player&) = delete;
        music_player(music_player&&) = delete;
        music_player& operator=(music_player&&) = delete;

        /** @brief The music @p reference names, read and parsed on a miss and kept while held; null (logged) on
         * failure. */
        std::shared_ptr<const assets::music> load(const std::string& reference);

        /**
         * @brief Stops what plays and plays @p music from its state @p state,
         *        its first segment starting a lookahead from now. Loads every
         *        clip the music names first.
         * @return False (logged) for a null music or an unknown state.
         */
        bool play(std::shared_ptr<const assets::music> music, const std::string& state);

        /** @brief Fades every voice of the music out over @p fade_seconds from a lookahead ahead, and ends it. */
        void stop(double fade_seconds = 0.0);

        /**
         * @brief Moves the music to state @p name on the boundary its transition
         *        names (see the class notes). No-op, true, for the state it is
         *        moving to already.
         * @return False (logged) with no music playing or for an unknown state.
         */
        bool set_state(const std::string& name);

        /** @brief The state last asked for (empty with no music playing). */
        const std::string& state() const noexcept
        {
            return m_state;
        }

        bool is_playing() const noexcept
        {
            return m_music != nullptr;
        }

        /** @brief Sets the parameter @p name the stems following it read, from the next @ref update. */
        void set_parameter(const std::string& name, float value);
        float parameter(const std::string& name) const;

        /**
         * @brief Plays the stinger @p name on its next beat or bar.
         * @return The mix frame it starts on; 0 (logged) with no music playing or for an unknown stinger.
         */
        std::uint64_t play_stinger(const std::string& name);

        /** @brief Sets how far ahead of the mix a change is scheduled at least, in mix frames. */
        void set_lookahead(std::uint64_t frames) noexcept
        {
            m_lookahead = frames;
        }

        /** @brief The frames of a beat of the playing music; 0 with none. */
        double beat_frames() const noexcept;

        /**
         * @brief The mix frame the first downbeat of the segment playing at
         *        @p frame lands on (the latest scheduled to start by then); 0
         *        with none.
         */
        std::uint64_t segment_start_at(std::uint64_t frame) const noexcept;

        /** @brief The voices the music plays or has scheduled, its stingers' included. */
        std::vector<core::audio_voice_id> voices() const;

        /** @brief Schedules what comes next, turns the stems by their parameters and fades, and emits the beats
         * reached. */
        void update();

    private:
        struct scheduled_segment;

        // Starts @p segment's stems so its first downbeat lands on @p start, as state @p state.
        void schedule(const assets::music_segment& segment, const std::string& state, std::uint64_t start);
        // The frames of segment @p segment.
        std::uint64_t length_of(const assets::music_segment& segment) const noexcept;
        std::uint64_t pickup_of(const assets::music_segment& segment) const noexcept;
        // The segment the music plays after the last one scheduled.
        const assets::music_segment* next_segment();
        std::shared_ptr<core::audio_clip> clip_of(const std::string& reference);
        void emit_beats(std::uint64_t now);

        core::audio* m_mixer;
        core::event_bus* m_events;
        reference_resolver m_resolve;
        clip_loader m_load;
        std::uint64_t m_lookahead{k_default_lookahead};
        std::unordered_map<std::string, std::weak_ptr<const assets::music>> m_cache;

        std::shared_ptr<const assets::music> m_music;
        std::unordered_map<std::string, std::shared_ptr<core::audio_clip>> m_clips;
        std::unordered_map<std::string, float> m_parameters;
        // The state asked for last, the state whose playlist the next segment comes from and where in it.
        std::string m_state;
        std::string m_playlist_state;
        std::size_t m_playlist_next{0};
        std::vector<std::unique_ptr<scheduled_segment>> m_segments;
        std::vector<core::audio_voice_id> m_stingers;
        // The last mix frame whose beats were emitted, and whether any were.
        std::uint64_t m_beats_through{0};
        bool m_beats_started{false};
    };
} // namespace runtime
