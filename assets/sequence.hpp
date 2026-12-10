// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sequence.hpp
 * @brief A sequence: a timeline of tracks for a cutscene or a scripted
 *        sequence, which moves nodes, cuts between cameras, shows and hides
 *        nodes, plays animation clips and sounds and emits events as its
 *        time passes.
 *
 * A sequence is a JSON file whose name ends in @c .sequence.json (the asset
 * database lists it under the @c sequence importer), which a
 * @c runtime::sequence_player_component plays
 * (runtime/components/sequence_player_component.hpp):
 * @code{.json}
 * {
 *     "format": "alphaengine.sequence",
 *     "version": 1,
 *     "length": 6.0,
 *     "tracks": [
 *         { "type": "transform", "target": "camera_a", "interpolation": "smooth", "keys": [
 *             { "time": 0.0, "position": [-6, 0, 2] },
 *             { "time": 3.0, "position": [-3, 2, 2], "rotation": [0.92, 0, 0.1, 0.36] } ] },
 *         { "type": "camera", "keys": [ { "time": 0.0, "camera": "camera_a" }, { "time": 3.0, "camera": "camera_b" } ]
 * }, { "type": "active", "target": "door", "keys": [ { "time": 4.0, "active": false } ] }, { "type": "animation",
 * "target": "robot", "keys": [ { "time": 1.0, "clip": "walk", "fade": 0.2, "loop": true } ] }, { "type": "audio",
 * "target": "speaker", "keys": [ { "time": 2.0 } ] }, { "type": "event", "keys": [ { "time": 5.5, "event":
 * "cutscene_done" } ] }
 *     ]
 * }
 * @endcode
 *
 * @c length is the sequence's duration in seconds. A track has a @c type,
 * the node it drives by name (@c target; none for a @c camera or @c event
 * track, whose keys name what they act on; optional for a @c dialogue
 * track) and its @c keys, each at a
 * @c time from 0 to @c length, which need not be in order:
 * - @c transform keys set a node's local @c position, @c rotation (a
 *   quaternion, w first) and @c scale, each optional; between two keys
 *   holding a channel it is interpolated (linearly, or eased in and out
 *   with @c "interpolation": "smooth"; a rotation along the shortest arc),
 *   and before the first or after the last it holds the nearest key's.
 * - @c camera keys name the camera node that renders from their time on.
 * - @c active keys set the target's active flag from their time on.
 * - @c animation keys play a clip, by name, on the target's animator, with
 *   a cross-fade of @c fade seconds, looping unless @c loop is false.
 * - @c audio keys play the target's audio source, or, with a @c sound
 *   (a sound container's path or GUID, assets/sound_container.hpp), that
 *   sound as the source plays.
 * - @c event keys emit the event their @c event names to the scripts
 *   (as @c events.emit does) and to native code.
 * - @c dialogue keys say the dialogue line their @c line names
 *   (assets/dialogue.hpp), spoken from the track's @c target when it names
 *   one, else in no place.
 *
 * The first three hold a state at every time, which a player poses as it
 * plays or is moved to a time (a tool scrubbing it, say); the last four
 * are triggers, fired when a playing sequence's time passes them. An
 * @c "editor" field, at the top level, in a track or in a key, is left for
 * the tools and never read here.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The ending of a sequence's file name. */
    inline constexpr std::string_view sequence_extension = ".sequence.json";

    /** @brief Whether @p path names a sequence, by its @c .sequence.json ending (in any case). */
    ALPHA_API bool is_sequence_path(std::string_view path) noexcept;

    /** @brief What a track drives. */
    enum class sequence_track_kind
    {
        transform,
        camera,
        active,
        animation,
        audio,
        event,
        dialogue,
    };

    /** @brief The name a track's kind has in a file (@c "transform" ...). */
    ALPHA_API std::string_view sequence_track_kind_name(sequence_track_kind kind) noexcept;

    /** @brief The kind a track's @c type names, or nothing. */
    ALPHA_API std::optional<sequence_track_kind> parse_sequence_track_kind(std::string_view name) noexcept;

    /** @brief Whether a track of @p kind holds a state at every time (transform, camera, active) rather than firing. */
    ALPHA_API bool sequence_track_holds_state(sequence_track_kind kind) noexcept;

    /** @brief One key of a track: its time and what its track's kind reads of it. */
    struct sequence_key
    {
        float time{0.0f};
        /** @brief A transform key's channels. */
        std::optional<core::math::vec3> position;
        std::optional<core::math::quat> rotation;
        std::optional<core::math::vec3> scale;
        /**
         * @brief A camera key's camera node, an animation key's clip, an audio key's sound, an event key's event, a
         *        dialogue key's line.
         */
        std::string name;
        /** @brief An active key's flag; an animation key's loop. */
        bool flag{true};
        /** @brief An animation key's cross-fade, in seconds. */
        float fade{0.0f};
    };

    /** @brief One track: its kind, the node it drives, how it interpolates, and its keys in time order. */
    struct sequence_track
    {
        sequence_track_kind kind{sequence_track_kind::transform};
        std::string target;
        /** @brief A transform track's keys are eased in and out rather than interpolated linearly. */
        bool smooth{false};
        std::vector<sequence_key> keys;
    };

    /** @brief A sequence: its length in seconds and its tracks. */
    struct sequence
    {
        float length{0.0f};
        std::vector<sequence_track> tracks;
    };

    /**
     * @brief The sequence the JSON @p text describes, @p label naming it in
     *        a message; @c std::nullopt, with the reason in @p error (naming
     *        the track by its number from 1), when it is not a sequence: an
     *        unknown type or field, a missing target, a key outside the
     *        length or without what its kind reads, or an invalid value.
     */
    ALPHA_API std::optional<sequence> parse_sequence(std::string_view text, std::string_view label, std::string& error);

    /** @brief A transform track's channels at a time; a channel no key of the track holds is empty. */
    struct sequence_transform
    {
        std::optional<core::math::vec3> position;
        std::optional<core::math::quat> rotation;
        std::optional<core::math::vec3> scale;
    };

    /** @brief The channels of the transform track @p track at @p time (see the file notes). */
    ALPHA_API sequence_transform sample_sequence_transform(const sequence_track& track, float time);

    /** @brief The last key of @p track at or before @p time, or null when its first key is later. */
    ALPHA_API const sequence_key* sequence_key_at(const sequence_track& track, float time) noexcept;

    /**
     * @brief The keys of @p track a time moving from @p from to @p to passes:
     *        those after @p from and at or before @p to, in time order. A
     *        playing sequence fires its triggers' keys each frame this way,
     *        from a @p from below 0 on its first frame, so keys at 0 fire.
     */
    ALPHA_API std::vector<const sequence_key*> sequence_keys_between(const sequence_track& track, float from, float to);
} // namespace assets
