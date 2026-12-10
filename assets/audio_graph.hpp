// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_graph.hpp
 * @brief A procedural sound as a graph of nodes, read from a
 *        `.audiograph.json` file and compiled into the program a voice runs
 *        (core/audio/audio_graph_voice.hpp), with no device.
 *
 * An audio graph file:
 * @code{.json}
 * {
 *     "format": "alphaengine.audio_graph",
 *     "version": 1,
 *     "nodes": [
 *         { "id": "strength", "type": "parameter", "name": "wind", "default": 0.5 },
 *         { "id": "air", "type": "noise" },
 *         { "id": "pitch", "type": "map_range", "inputs": { "in": { "from": "strength" },
 *           "out_min": 300, "out_max": 1500 } },
 *         { "id": "band", "type": "bandpass", "inputs": { "in": { "from": "air" },
 *           "cutoff": { "from": "pitch" }, "q": 1.5 } },
 *         { "id": "level", "type": "gain", "inputs": { "in": { "from": "band" }, "gain": { "from": "strength" } } },
 *         { "id": "out", "type": "output", "inputs": { "in": { "from": "level" } } }
 *     ]
 * }
 * @endcode
 *
 * Each node has an @c id, a @c type and its @c inputs, each a constant or a
 * connection, @c {"from": "<node id>"}, with an @c "output" for a node of
 * more than one (a clip's @c left and @c right); an input left out takes
 * its default. The types, their inputs (with their defaults) and settings:
 * - @c parameter (@c name, @c default, @c min, @c max): a value the game
 *   sets while the sound plays, ramped across a block.
 * - @c trigger (@c name): a pulse the game fires.
 * - @c clip (@c clip by VFS path or GUID, @c loop, @c autoplay; @c trigger
 *   0, @c rate 1): a decoded clip from its start on each trigger; outputs
 *   @c left and @c right.
 * - @c sine, @c saw, @c square, @c triangle (@c frequency 440 Hz,
 *   @c amplitude 1, @c sync 0, which restarts its cycle).
 * - @c noise (@c amplitude 1): white noise.
 * - @c envelope (@c trigger 0, @c release 0, @c attack 0.01 s, @c decay
 *   0.1 s, @c sustain 0.7, @c release_time 0.3 s, @c hold 0 s): 0 to 1
 *   through attack, decay and sustain from each trigger, released by the
 *   @c release input or after @c hold seconds at the sustain when @c hold
 *   is above 0.
 * - @c lowpass, @c highpass, @c bandpass (@c in 0, @c cutoff 1000 Hz,
 *   @c q 0.707): a biquad filter.
 * - @c delay (@c max_time 1 s; @c in 0, @c time 0.25 s, at least a block):
 *   what @c in was @c time ago; the only node a cycle may pass through.
 * - @c gain (@c in 0, @c gain 1), @c mix (@c in1 to @c in6, 0: their sum),
 *   @c add (@c a 0, @c b 0), @c multiply (@c a 1, @c b 1), @c map_range
 *   (@c in 0, @c in_min 0, @c in_max 1, @c out_min 0, @c out_max 1),
 *   @c clamp (@c in 0, @c min 0, @c max 1).
 * - @c random (@c trigger 0, @c min 0, @c max 1): a value drawn on each
 *   trigger, held between.
 * - @c timer (@c interval 1 s): a pulse every interval.
 * - @c output: exactly one, mono (@c in) or stereo (@c left and @c right).
 *
 * Every node has one output, @c out, but a clip. An @c "editor" field, at
 * the top level or in a node, is left for the tools and never read here.
 */

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/audio/audio_graph_voice.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The ending of an audio graph's file name. */
    inline constexpr std::string_view audio_graph_extension = ".audiograph.json";

    /** @brief Whether @p path names an audio graph, by its @c .audiograph.json ending (in any case). */
    ALPHA_API bool is_audio_graph_path(std::string_view path) noexcept;

    /** @brief An input of a node: a constant, or the output of another node. */
    struct audio_graph_input
    {
        float constant{0.0f};
        /** @brief The node it reads, by id; empty for a constant. */
        std::string from;
        /** @brief The output of that node it reads; empty for its only one. */
        std::string output;
    };

    /** @brief A node of an audio graph, as the file holds it. */
    struct audio_graph_node
    {
        std::string id;
        std::string type;
        std::map<std::string, audio_graph_input, std::less<>> inputs;
        /** @brief A parameter's or a trigger's name; a clip's clip. */
        std::string name;
        /** @brief A parameter's default, minimum and maximum; a delay's longest time in @c max. */
        float initial{0.0f};
        float min{0.0f};
        float max{1.0f};
        bool loop{false};
        bool autoplay{false};
    };

    /** @brief An audio graph file (see the file comment). */
    struct audio_graph
    {
        std::vector<audio_graph_node> nodes;
    };

    /**
     * @brief The graph the JSON @p text describes, @p label naming it in
     *        @p error when it is not one: an unknown type, input or field,
     *        two nodes of one id, or a value of the wrong kind.
     */
    ALPHA_API std::optional<audio_graph>
    parse_audio_graph(std::string_view text, std::string_view label, std::string& error);

    /**
     * @brief The program @p graph runs as, its steps in the order their
     *        connections need them; @c std::nullopt, with the reason naming
     *        the node in @p error, for a connection to a node or an output
     *        that is not there, no output node or two, two parameters or
     *        triggers of one name, or a cycle that passes through no delay.
     */
    ALPHA_API std::optional<core::audio_graph_program> compile_audio_graph(const audio_graph& graph,
                                                                           std::string& error);

    /** @brief @ref parse_audio_graph then @ref compile_audio_graph, @p label naming the file in @p error. */
    ALPHA_API std::optional<core::audio_graph_program>
    load_audio_graph_program(std::string_view text, std::string_view label, std::string& error);
} // namespace assets
