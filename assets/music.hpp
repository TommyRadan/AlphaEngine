// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file music.hpp
 * @brief Interactive music: a tempo, segments of stems played in lock step,
 *        states that name what plays, the transitions between them on a beat
 *        or a bar, and stingers, read from a `.music.json` file with no
 *        device.
 *
 * A music file:
 * @code{.json}
 * {
 *     "format": "alphaengine.music",
 *     "version": 1,
 *     "tempo": 120,
 *     "beats_per_bar": 4,
 *     "segments": [
 *         { "name": "explore", "bars": 4, "stems": [
 *             { "clip": "audio/music/explore_pad.ogg" },
 *             { "clip": "audio/music/explore_drums.ogg",
 *               "parameter": "intensity", "range": [0.3, 1], "fade": [0.2, 0] }
 *         ] },
 *         { "name": "riser", "bars": 1, "entry": 1, "stems": [
 *             { "clip": "audio/music/riser.ogg" }
 *         ] },
 *         { "name": "combat", "bars": 4, "stems": [
 *             { "clip": "audio/music/combat.ogg" }
 *         ] }
 *     ],
 *     "states": [
 *         { "name": "explore", "segments": ["explore"] },
 *         { "name": "combat", "segments": ["combat"] }
 *     ],
 *     "transitions": [
 *         { "from": "explore", "to": "combat", "at": "bar", "fade_out": 0.5, "segment": "riser" },
 *         { "from": "*", "to": "explore", "at": "end", "fade_in": 1.0 }
 *     ],
 *     "stingers": [ { "name": "hit", "clip": "audio/music/hit.ogg", "at": "beat" } ]
 * }
 * @endcode
 *
 * The @c tempo is in beats a minute and @c beats_per_bar is the time
 * signature's upper number. A segment is @c bars bars long: its stems' clips
 * start together, @c entry beats (a pickup, 0 by default) before the
 * segment's first downbeat, and the segment ends (where it loops or the next
 * one starts) after its bars, while what of its clips lies past that end, a
 * tail, plays on under the next. A stem plays at its @c gain, and, when it
 * names a @c parameter, only within its @c range of that parameter, fading
 * in and out over the @c fade (in, out) at its ends as a sound container's
 * blend does. A state plays its @c segments in order, over and over. A
 * transition from one state (or @c "*", any) to another takes the old state
 * out and the new one in on a boundary (@c at: @c "now", the next
 * @c "beat", the next @c "bar" — the default — or the @c "end" of the
 * playing segment), the old one fading out over @c fade_out seconds and the
 * new one in over @c fade_in, with a @c segment played once between them
 * when it names one. A stinger is a clip played over the music on the next
 * beat or bar, at its @c gain. A clip is named by VFS path or GUID; an
 * @c "editor" field anywhere is left for the tools and never read here.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The ending of a music file's name. */
    inline constexpr std::string_view music_extension = ".music.json";

    /** @brief Whether @p path names a music file, by its @c .music.json ending (in any case). */
    ALPHA_API bool is_music_path(std::string_view path) noexcept;

    /** @brief Where on the music's grid a change lands. */
    enum class music_boundary : std::uint8_t
    {
        now,
        beat,
        bar,
        end, // of the playing segment
    };

    /** @brief The name a boundary has in a file (@c "now", @c "beat", @c "bar", @c "end"). */
    ALPHA_API std::string_view music_boundary_name(music_boundary boundary) noexcept;

    /** @brief One stem of a segment: a clip, its gain, and the range of a parameter it plays in. */
    struct music_stem
    {
        std::string clip;
        float gain{1.0f};
        // The parameter it follows (empty: it always plays), its range and its fades in and out at the range's ends.
        std::string parameter;
        float range_min{0.0f};
        float range_max{1.0f};
        float fade_in{0.0f};
        float fade_out{0.0f};
    };

    /** @brief A segment: its length in bars, its pickup in beats, and its stems. */
    struct music_segment
    {
        std::string name;
        std::uint32_t bars{1};
        float entry_beats{0.0f};
        std::vector<music_stem> stems;
    };

    /** @brief A state: the segments it plays in turn, by index into @ref music::segments. */
    struct music_state
    {
        std::string name;
        std::vector<std::size_t> segments;
    };

    /** @brief A transition between two states; @c from empty for any state. */
    struct music_transition
    {
        std::string from;
        std::string to;
        music_boundary at{music_boundary::bar};
        float fade_out{0.0f};
        float fade_in{0.0f};
        // A segment played once between the two, by index; none when absent.
        std::optional<std::size_t> segment;
    };

    /** @brief A stinger: a clip over the music on the next beat or bar. */
    struct music_stinger
    {
        std::string name;
        std::string clip;
        music_boundary at{music_boundary::beat};
        float gain{1.0f};
    };

    /**
     * @brief An interactive music file (see the file comment), and, not part
     *        of the file, the VFS canonical identity of the file it was read
     *        from.
     */
    struct music
    {
        double tempo{120.0};
        std::uint32_t beats_per_bar{4};
        std::vector<music_segment> segments;
        std::vector<music_state> states;
        std::vector<music_transition> transitions;
        std::vector<music_stinger> stingers;
        std::string key;

        /** @brief The state named @p name, or null. */
        const music_state* find_state(std::string_view name) const noexcept;
        /** @brief The stinger named @p name, or null. */
        const music_stinger* find_stinger(std::string_view name) const noexcept;
        /**
         * @brief The transition from @p from to @p to: the first naming both,
         *        else the first from any state to @p to; null for none.
         */
        const music_transition* find_transition(std::string_view from, std::string_view to) const noexcept;
        /** @brief Every clip the music names, each once. */
        std::vector<std::string> clips() const;
    };

    /**
     * @brief The music the JSON @p text describes, @p label naming it in
     *        @p error when it is not one: a tempo or time signature out of
     *        bounds, a segment of no bars or stems, a state naming a segment
     *        that is not there, or a transition or stinger that names an
     *        unknown state, segment or boundary.
     */
    ALPHA_API std::optional<music> parse_music(std::string_view text, std::string_view label, std::string& error);

    /**
     * @brief The gain @p stem has at the value @p value of its parameter: 1
     *        for a stem with no parameter; within its range 1, rising from 0
     *        over its fade in and falling to 0 over its fade out; 0 outside.
     */
    ALPHA_API float music_stem_gain(const music_stem& stem, float value) noexcept;

    /** @brief The frames of a beat of @p tempo beats a minute at @p sample_rate. */
    ALPHA_API double music_beat_frames(double tempo, std::uint32_t sample_rate) noexcept;

    /**
     * @brief The first frame at or after @p earliest that lands on @p boundary
     *        of a grid of beats of @p beat_frames frames, @p beats_per_bar to a
     *        bar, whose first downbeat is frame @p origin: @p earliest itself
     *        for @ref music_boundary::now, the next beat or the next bar;
     *        @ref music_boundary::end is the caller's (the segment's end).
     */
    ALPHA_API std::uint64_t next_music_boundary(std::uint64_t origin,
                                                double beat_frames,
                                                std::uint32_t beats_per_bar,
                                                std::uint64_t earliest,
                                                music_boundary boundary) noexcept;
} // namespace assets
