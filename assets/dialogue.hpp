// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file dialogue.hpp
 * @brief Dialogue: spoken lines, each tying a speaker and a line of text in
 *        the string tables to the audio that speaks it in each locale, read
 *        from a `.dialogue.json` file with no device.
 *
 * A dialogue file:
 * @code{.json}
 * {
 *     "format": "alphaengine.dialogue",
 *     "version": 1,
 *     "audio": "audio/dialogue/{locale}/{id}.ogg",
 *     "lines": [
 *         { "id": "guard_hello", "speaker": "speaker.guard", "text_key": "dialogue.guard_hello" },
 *         { "id": "guard_alarm", "speaker": "speaker.guard", "text_key": "dialogue.guard_alarm",
 *           "priority": 200, "channel": "barks" },
 *         { "id": "thought", "text_key": "dialogue.thought", "audio": null, "duration": 2.5,
 *           "priority": 50, "droppable": true }
 *     ]
 * }
 * @endcode
 *
 * Each line has an @c id, unique across every dialogue file of the game, the
 * string-table key of its text (@c text_key) and, optionally, of its
 * speaker's name (@c speaker). Its audio is the file the pattern names (the
 * line's own @c audio, else the file's), with @c {locale} and @c {id}
 * replaced: the pattern is tried for the locale shown, then each locale it
 * falls back to (@c "de-at", then @c "de"), then the same for the default
 * locale, as the string tables' text is looked up
 * (@ref dialogue_audio_candidates), and the first file that is there
 * plays. A line whose @c audio is @c null, or whose pattern names no file,
 * is silent and lasts its @c duration, else a time its text's length gives
 * (@ref dialogue_text_seconds). A line plays on its @c channel (@c "main"
 * unless named), one line at a time, by its @c priority, 0 to 255 (128
 * unless named): a higher one interrupts the line playing, an equal one
 * waits its turn, and a lower one waits as well unless the line is
 * @c droppable, when it is dropped. An @c "editor" field anywhere is left
 * for the tools and never read here. The player is runtime/dialogue.hpp.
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
    /** @brief The ending of a dialogue file's name. */
    inline constexpr std::string_view dialogue_extension = ".dialogue.json";

    /** @brief Whether @p path names a dialogue file, by its @c .dialogue.json ending (in any case). */
    ALPHA_API bool is_dialogue_path(std::string_view path) noexcept;

    /** @brief One spoken line. */
    struct dialogue_line
    {
        std::string id;
        /** @brief The string-table key of the speaker's name; empty for none. */
        std::string speaker;
        /** @brief The string-table key of the line's text. */
        std::string text_key;
        /** @brief The pattern of its audio's path; empty for a silent line. */
        std::string audio;
        std::string channel{"main"};
        std::uint8_t priority{128};
        /** @brief Whether the line is dropped, rather than queued, when its channel plays a higher one. */
        bool droppable{false};
        /** @brief How long a silent line lasts, in seconds; its text's time (@ref dialogue_text_seconds) when absent.
         */
        std::optional<float> duration;
    };

    /** @brief A dialogue file (see the file comment). */
    struct dialogue
    {
        std::vector<dialogue_line> lines;

        /** @brief The line @p id names, or null. */
        const dialogue_line* find(std::string_view id) const noexcept;
    };

    /**
     * @brief The dialogue the JSON @p text describes, @p label naming it in
     *        @p error when it is not one: a line without an id or a text
     *        key, two lines of one id, a priority out of range, or a field of
     *        the wrong kind.
     */
    ALPHA_API std::optional<dialogue> parse_dialogue(std::string_view text, std::string_view label, std::string& error);

    /** @brief @p pattern with @c {locale} replaced by @p locale and @c {id} by @p id. */
    ALPHA_API std::string dialogue_audio_path(std::string_view pattern, std::string_view id, std::string_view locale);

    /**
     * @brief The paths a line's audio is looked for at, in order: @p pattern
     *        for @p locale, each locale it falls back to
     *        (@c assets::parent_locale), then @p default_locale and its
     *        fallbacks, each path once; none for an empty pattern.
     */
    ALPHA_API std::vector<std::string> dialogue_audio_candidates(std::string_view pattern,
                                                                 std::string_view id,
                                                                 std::string_view locale,
                                                                 std::string_view default_locale);

    /**
     * @brief How long a silent line of @p text shows, in seconds: half a
     *        second and a fifteenth of a second for each character (each
     *        UTF-8 codepoint), at least a second and a half.
     */
    ALPHA_API double dialogue_text_seconds(std::string_view text) noexcept;
} // namespace assets
