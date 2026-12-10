// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sound_container.hpp
 * @brief Sound containers: a sound as a tree whose leaves are clips and whose
 *        nodes choose among them at random, in sequence, by a switch's value
 *        or blend them by a parameter, read from and written to a
 *        `.sound.json` file with no device.
 *
 * A container file:
 * @code{.json}
 * {
 *     "format": "alphaengine.sound",
 *     "version": 1,
 *     "root": {
 *         "type": "switch", "switch": "surface", "default": "stone",
 *         "children": [
 *             { "type": "random", "case": "stone", "avoid_repeat": 1, "pitch": [0.95, 1.05], "children": [
 *                 { "type": "clip", "clip": "audio/step_stone_1.ogg" },
 *                 { "type": "clip", "clip": "audio/step_stone_2.ogg", "weight": 2 } ] },
 *             { "type": "clip", "case": "grass", "clip": "5d41402abc4b2a76b9719d911017c592" }
 *         ]
 *     }
 * }
 * @endcode
 *
 * Every node has a @c type:
 * - @c clip, a leaf, plays the clip @c clip names (a VFS path, or the GUID
 *   of the asset), looping with @c loop.
 * - @c random plays one child, chosen by the children's @c weight (1 by
 *   default), never one of the last @c avoid_repeat it chose (while others
 *   are left), or with @c shuffle each child once in a random order before
 *   any again.
 * - @c sequence plays, with @c "mode": "step" (the default), the next child
 *   each time it plays, and with @c "mode": "chain" every child in order, each
 *   starting @c gap seconds after the one before ends.
 * - @c switch plays the child whose @c case is the value of the switch its
 *   @c switch names (set on the playing source, or globally), or the one
 *   whose case is its @c default when no value is set.
 * - @c blend plays every child at once, each at a gain its @c range of the
 *   parameter its @c parameter names gives (@ref sound_blend_gain): full
 *   within the range, fading in over the @c fade (in, out) at its two ends,
 *   silent outside it.
 *
 * Any node varies each play: a @c gain, @c pitch and @c start_offset (seconds
 * into the clip) drawn from a range (@c [min, max], or one number) and
 * multiplied (gain, pitch) or added (start offset) down the tree, a @c delay
 * in seconds added the same way, and the @c priority (0 to 255) and
 * @c concurrency group (@c core::audio_play_params) of the voices under it,
 * the nearest node's that sets one. A @c name labels a node for a tool, and
 * an @c "editor" field anywhere is left for the tools and never read here.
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
    /** @brief The ending of a sound container's file name. */
    inline constexpr std::string_view sound_container_extension = ".sound.json";

    /** @brief Whether @p path names a sound container, by its @c .sound.json ending (in any case). */
    ALPHA_API bool is_sound_container_path(std::string_view path) noexcept;

    /** @brief What a node of a sound container does (see the file comment). */
    enum class sound_node_type : std::uint8_t
    {
        clip,
        random,
        sequence,
        switched,
        blend,
    };

    /** @brief The name a node's type has in a file (@c "clip", @c "random", ..., @c "switch" for @c switched). */
    ALPHA_API std::string_view sound_node_type_name(sound_node_type type) noexcept;

    /** @brief How a sequence node plays its children. */
    enum class sound_sequence_mode : std::uint8_t
    {
        step,  // the next child each play
        chain, // every child in order, one after another
    };

    /** @brief A range a value is drawn from, uniformly, each play: one value when @c min and @c max are equal. */
    struct sound_range
    {
        float min{0.0f};
        float max{0.0f};

        bool operator==(const sound_range&) const = default;
    };

    /** @brief One node of a sound container's tree; which fields it reads follows its @ref type. */
    struct sound_node
    {
        sound_node_type type{sound_node_type::clip};
        /** @brief A label for a tool. */
        std::string name;

        // A clip leaf's clip, by VFS path or GUID, and whether it loops.
        std::string clip;
        bool loop{false};

        // Every node's variation of a play.
        sound_range gain{1.0f, 1.0f};
        sound_range pitch{1.0f, 1.0f};
        sound_range start_offset{0.0f, 0.0f};
        float delay{0.0f};
        std::optional<std::uint8_t> priority;
        std::string concurrency;

        // What the node is as a child: its weight under a random node, its
        // case under a switch, and its range of the parameter and its fades
        // (in, out) under a blend.
        float weight{1.0f};
        std::string case_value;
        sound_range range{0.0f, 1.0f};
        sound_range fade{0.0f, 0.0f};

        // A random node's window of repeats avoided, and whether it shuffles.
        std::uint32_t avoid_repeat{0};
        bool shuffle{false};

        // A sequence node's mode, and the seconds between children it chains.
        sound_sequence_mode mode{sound_sequence_mode::step};
        float gap{0.0f};

        // A switch node's switch and the case it plays when it has no value.
        std::string switch_name;
        std::string default_case;

        // A blend node's parameter.
        std::string parameter;

        std::vector<sound_node> children;

        bool operator==(const sound_node&) const = default;
    };

    /**
     * @brief A sound container: its tree, and, not part of the file, the VFS
     *        canonical identity (@c core::vfs::canonical_key) of the file it
     *        was loaded from (empty for one built in memory), by which a
     *        scene file names it.
     */
    struct sound_container
    {
        sound_node root;
        std::string key;

        /** @brief Whether the two have the same tree; their keys are not compared. */
        bool operator==(const sound_container& other) const noexcept
        {
            return root == other.root;
        }
    };

    /**
     * @brief The sound container the JSON @p text describes, @p label naming
     *        it in @p error when it is not one: an unknown type or field
     *        value, a clip leaf with no clip or children, a branch with
     *        none, a range whose minimum is above its maximum or a gain,
     *        pitch, weight, delay, gap or fade out of bounds.
     */
    ALPHA_API std::optional<sound_container>
    parse_sound_container(std::string_view text, std::string_view label, std::string& error);

    /**
     * @brief @p container as the JSON of its file, with the fields that hold
     *        their defaults left out, so @ref parse_sound_container reads back
     *        the same tree.
     */
    ALPHA_API std::string write_sound_container(const sound_container& container);

    /**
     * @brief The gain a blend node's child @p child has at the value @p value
     *        of the blend's parameter: 1 within its range, rising linearly
     *        from 0 over its fade in at the range's start and falling to 0
     *        over its fade out at its end, 0 outside it.
     */
    ALPHA_API float sound_blend_gain(const sound_node& child, float value) noexcept;

    /** @brief Every clip @p container's leaves name, in the order the tree holds them, each once. */
    ALPHA_API std::vector<std::string> sound_container_clips(const sound_container& container);
} // namespace assets
