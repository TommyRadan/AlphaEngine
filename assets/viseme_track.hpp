// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file viseme_track.hpp
 * @brief A spoken line's viseme track: the visemes (assets/visemes.hpp) of
 *        its words, timed to its audio, made from the audio and its
 *        transcript and kept in a `.visemes.json` file beside the audio.
 *        Device-free.
 *
 * A track is made in two steps. @ref find_speech_segments finds where the
 * audio speaks, frame by frame of 10 ms: a frame is speech when its energy
 * stands well above the clip's quiet (its 10th percentile, against its
 * 95th), or, a little above it, when its zero-crossing rate is that of a
 * fricative's noise; gaps of up to 80 ms are filled and runs shorter than
 * 40 ms dropped. @ref align_visemes then spreads the transcript's words over
 * those segments: each word goes to the segment its middle falls in, by its
 * phonemes' share of the line's ordinary length (@ref phoneme_weight)
 * against the segments' share of its speech, and each segment's words fill
 * it, their phonemes in proportion to their weights; the track keys each
 * phoneme's viseme where it starts and silence where a segment ends.
 *
 * A track file:
 * @code{.json}
 * { "format": "alphaengine.visemes", "version": 1, "duration_ms": 1520,
 *   "keys": [ [0, "sil"], [210, "ou"], [270, "aa"], [400, "nn"], [520, "sil"] ] }
 * @endcode
 * Each key is the millisecond it starts at and its viseme (@ref
 * viseme_name), in order of time, the first at 0. The cook writes one for
 * each dialogue line's audio it finds a transcript for, at the audio's path
 * with its extension replaced (@ref viseme_track_path); one already in the
 * content ships as it is.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/visemes.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The ending of a viseme track file's name. */
    inline constexpr std::string_view viseme_track_extension = ".visemes.json";

    /** @brief Whether @p path names a viseme track file, by its @c .visemes.json ending (in any case). */
    ALPHA_API bool is_viseme_track_path(std::string_view path) noexcept;

    /**
     * @brief The path of the viseme track of the audio at @p audio_path: the
     *        path with its file's extension replaced by @c .visemes.json
     *        (@c "audio/en/hello.ogg" gives @c "audio/en/hello.visemes.json").
     */
    ALPHA_API std::string viseme_track_path(std::string_view audio_path);

    /** @brief A viseme of a track, from @ref time seconds on. */
    struct viseme_key
    {
        float time{0.0f};
        viseme value{viseme::sil};

        bool operator==(const viseme_key&) const = default;
    };

    /** @brief A line's visemes over its audio's @ref duration in seconds: keys in order of time, the first at 0. */
    struct viseme_track
    {
        float duration{0.0f};
        std::vector<viseme_key> keys;

        bool operator==(const viseme_track&) const = default;
    };

    /** @brief A stretch of audio that speaks, in seconds. */
    struct speech_segment
    {
        float start{0.0f};
        float end{0.0f};
    };

    /**
     * @brief Where the mono audio @p samples, at @p sample_rate frames a
     *        second, speaks (see the file comment), in order.
     */
    ALPHA_API std::vector<speech_segment> find_speech_segments(std::span<const float> samples,
                                                               std::uint32_t sample_rate);

    /**
     * @brief The track of the words @p words (each its phonemes, in order)
     *        spread over the speech @p segments of audio @p duration seconds
     *        long (see the file comment); silence throughout without words or
     *        segments.
     */
    ALPHA_API viseme_track align_visemes(std::span<const speech_segment> segments,
                                         std::span<const std::vector<phoneme>> words,
                                         float duration);

    /**
     * @brief The track of a line whose audio is @p samples (interleaved, of
     *        @p channels channels at @p sample_rate frames a second, mixed to
     *        mono) and whose words are @p transcript (English, read with
     *        @ref word_phonemes).
     */
    ALPHA_API viseme_track make_viseme_track(std::span<const float> samples,
                                             std::uint32_t channels,
                                             std::uint32_t sample_rate,
                                             std::string_view transcript);

    /** @brief A weight for each viseme, in @c assets::viseme order. */
    using viseme_weights = std::array<float, viseme_count>;

    /**
     * @brief The visemes a line without a track shows at @p time seconds of
     *        its audio @p samples (interleaved, of @p channels channels at
     *        @p sample_rate frames a second), estimated from the 30 ms around
     *        that time: nothing (silence) below a level, @c SS for a
     *        fricative's noise, else the mouth open as wide as the level is
     *        loud, between @c aa and, as the sound brightens, @c E and @c ih.
     */
    ALPHA_API viseme_weights estimate_visemes(std::span<const float> samples,
                                              std::uint32_t channels,
                                              std::uint32_t sample_rate,
                                              float time) noexcept;

    /** @brief The viseme the track holds at @p time seconds: the last key's at or before it. */
    ALPHA_API viseme viseme_at(const viseme_track& track, float time) noexcept;

    /** @brief @p track as a track file's text (see the file comment), the same bytes for the same track. */
    ALPHA_API std::string write_viseme_track(const viseme_track& track);

    /**
     * @brief Reads a track file's @p text, or returns @c std::nullopt with
     *        the reason, naming @p label, in @p error: not a JSON object, not
     *        of the track format or of a version this build reads, a
     *        duration that is not a whole number of 0 or more, or keys that
     *        are not pairs of a whole millisecond, in order and from 0, and a
     *        viseme's name.
     */
    ALPHA_API std::optional<viseme_track>
    parse_viseme_track(std::string_view text, std::string_view label, std::string& error);
} // namespace assets
