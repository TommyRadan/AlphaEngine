// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file visual_script.hpp
 * @brief A visual script: a node behaviour described as a graph of events,
 *        flow and data, from which the Lua of a script is generated.
 *
 * A visual script is a JSON file whose name ends in @c .vscript.json (the
 * asset database lists it under the @c visual_script importer). It runs as
 * a Lua script does: attached to a node as a @c runtime::lua_behavior with
 * its path, the script host generates its Lua as it loads it, so it is
 * saved in a scene, reloaded when its file changes and limited as any
 * script is (runtime/scripting/script_host.hpp):
 * @code{.json}
 * {
 *     "format": "alphaengine.visual_script",
 *     "version": 1,
 *     "variables": [ { "name": "open", "type": "bool", "default": false } ],
 *     "nodes": [
 *         { "id": "enter", "type": "on_trigger_enter", "next": { "out": "is_player" } },
 *         { "id": "player", "type": "constant", "value": "player" },
 *         { "id": "other_name", "type": "node_name", "inputs": { "node": "enter.other" } },
 *         { "id": "named", "type": "equal", "inputs": { "a": "other_name", "b": "player" } },
 *         { "id": "is_player", "type": "branch", "inputs": { "condition": "named" }, "next": { "true": "toggle" } },
 *         { "id": "toggle", "type": "emit_event", "event": "door_toggle" }
 *     ]
 * }
 * @endcode
 *
 * Its @c variables are the script's properties (runtime/scripting/
 * lua_behavior.hpp): a scene saves them and the editor's Inspector edits
 * them. A variable has a @c name (an identifier), a @c type (@c bool,
 * @c number, @c string or @c vec3) and a @c default of that type (a
 * @c vec3 as an array of three).
 *
 * A node has an @c id (an identifier, unique in the graph), a @c type, the
 * fields its type takes, its @c inputs and, for a node that runs, the node
 * each of its flow outputs runs next (@c next, at most one node per
 * output; a @c sequence runs several in turn). An @c "editor" field, at
 * the top level or in a node, is left for the tools and never read here.
 *
 * **Events** start a flow: each runs the node its @c out names when its
 * hook is called, @c on_start once the node starts, @c on_update every
 * frame, @c on_trigger_enter and @c on_trigger_exit when a node overlaps
 * or leaves the node's trigger, @c on_collision_enter when its body
 * touches another, and @c on_event when another script emits the event
 * its @c event field names (@c events.emit, or an @c emit_event node).
 * **Flow** nodes run when the node before them names them, and their
 * **data** inputs are computed as they run. **Data** nodes have no flow:
 * each value is computed where an input reads it.
 *
 * An input is a node's value by its id, with one of the node's outputs
 * after a dot when it has several (@c "enter.other"; the first output when
 * it is left out), or a literal: a boolean, a number, or an array of three
 * numbers (a @c vec3). A string is never a literal, since it names a node:
 * a text is a @c constant node's value. An event's outputs (the node it
 * met, the frame's delta, an event's payload) hold in the flow that event
 * started, and are @c nil elsewhere.
 *
 * | type | fields | inputs | flow outputs | data outputs |
 * |------|--------|--------|--------------|--------------|
 * | @c on_start | | | @c out | |
 * | @c on_update | | | @c out | @c dt |
 * | @c on_trigger_enter, @c on_trigger_exit, @c on_collision_enter | | | @c out | @c other |
 * | @c on_event | @c event | | @c out | @c payload |
 * | @c branch | | @c condition | @c true, @c false | |
 * | @c sequence | | | @c first, @c second, @c third, @c fourth | |
 * | @c do_once | | | @c out | |
 * | @c flip_flop | | | @c a, @c b | @c is_a |
 * | @c delay | | @c seconds | @c out | |
 * | @c set_variable | @c variable | @c value | @c out | |
 * | @c set_active | | @c target, @c active | @c out | |
 * | @c set_position | | @c target, @c position | @c out | |
 * | @c move_to | | @c target, @c position, @c seconds | @c out, @c completed | |
 * | @c emit_event | @c event | @c payload | @c out | |
 * | @c play_audio | | @c target | @c out | |
 * | @c log | | @c message | @c out | |
 * | @c get_variable | @c variable | | | @c value |
 * | @c constant | @c value | | | @c value |
 * | @c self | | | | @c node |
 * | @c find_node | | @c name | | @c node |
 * | @c node_name | | @c node | | @c name |
 * | @c node_position | | @c node | | @c position |
 * | @c make_vec3 | | @c x, @c y, @c z | | @c value |
 * | @c equal, @c not_equal, @c less, @c greater | | @c a, @c b | | @c value |
 * | @c and, @c or | | @c a, @c b | | @c value |
 * | @c not | | @c x | | @c value |
 * | @c add, @c subtract, @c multiply, @c divide | | @c a, @c b | | @c value |
 * | @c vec3_length | | @c x | | @c value |
 *
 * A @c target input left out is the script's own node, as is a @c node
 * input of @c node_name or @c node_position; @c find_node finds
 * a node by name in the script's scene. @c do_once runs on the first time
 * only; @c flip_flop runs @c a, then @c b, in turn, and @c is_a says which
 * ran last. @c delay runs @c out after @c seconds of game time, and
 * @c move_to moves @c target to the local @c position over @c seconds,
 * running @c out at once and @c completed once it arrives; both carry on
 * from the frame's update. @c set_variable writes a variable, which
 * @c get_variable and the Inspector read. @c log writes @c message to the
 * engine's log, with the script's path.
 *
 * **Debugging.** The generated Lua records, in each instance, the step at
 * which each node of a flow last ran, which a tool reads back while the
 * game plays (@c runtime::lua_behavior::read_visual_script_trace), with
 * the variables (its properties).
 */

#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The ending of a visual script's file name. */
    inline constexpr std::string_view visual_script_extension = ".vscript.json";

    /** @brief Whether @p path names a visual script, by its @c .vscript.json ending. */
    ALPHA_API bool is_visual_script_path(std::string_view path) noexcept;

    /** @brief What a node type is to the graph: what starts a flow, what runs in one, what computes a value. */
    enum class visual_script_node_kind
    {
        event,
        flow,
        data,
    };

    /** @brief What a field of a node type holds. */
    enum class visual_script_field_kind
    {
        /** @brief An event's name. */
        event,
        /** @brief One of the graph's variables, by name. */
        variable,
        /** @brief A literal: a boolean, a number, a text or an array of three numbers. */
        literal,
    };

    /** @brief One field a node type takes. */
    struct visual_script_field
    {
        std::string_view name;
        visual_script_field_kind kind{visual_script_field_kind::literal};
    };

    /** @brief One type of node: its name, what it is, and its fields, inputs and outputs. */
    struct visual_script_node_type
    {
        std::string_view name;
        visual_script_node_kind kind{visual_script_node_kind::data};
        /** @brief The menu group a tool lists it under. */
        std::string_view category;
        std::span<const visual_script_field> fields;
        /** @brief The data inputs, in the order a tool draws them. */
        std::span<const std::string_view> inputs;
        /** @brief How many of @ref inputs the node needs; the rest it may go without. */
        std::size_t required_inputs{0};
        /** @brief The flow outputs; an event's or a flow node's, the first the one an editor joins first. */
        std::span<const std::string_view> flow_outputs;
        /** @brief The data outputs, the first the one an input names by the node's id alone. */
        std::span<const std::string_view> outputs;
    };

    /** @brief Every node type a visual script has, in menu order. */
    ALPHA_API std::span<const visual_script_node_type> visual_script_node_types() noexcept;

    /** @brief The node type named @p name, or null. */
    ALPHA_API const visual_script_node_type* find_visual_script_node_type(std::string_view name) noexcept;

    /** @brief The types a variable may have, in the order a tool lists them. */
    ALPHA_API std::span<const std::string_view> visual_script_variable_types() noexcept;

    /** @brief One variable of a visual script, as its script's property. */
    struct visual_script_variable
    {
        std::string name;
        /** @brief @c bool, @c number, @c string or @c vec3. */
        std::string type;
    };

    /** @brief What a visual script generates: its Lua and its variables. */
    struct visual_script_program
    {
        /** @brief The Lua of the script: a chunk that returns its class, as a @c .lua script does. */
        std::string source;
        std::vector<visual_script_variable> variables;
    };

    /**
     * @brief Generates the Lua of the visual script @p text, the JSON of a
     *        @c .vscript.json file, named @p label (its path) in the
     *        source and in a message.
     * @return The program, or @c std::nullopt with the reason in @p error,
     *         which names the node at fault as @c "node 'id'" or the
     *         variable as @c "variable 'name'": not a visual script's JSON,
     *         an unknown node type, field or input, a missing field or
     *         required input, an input or a @c next naming no node or no
     *         such output, a flow output into a node that does not run, a
     *         data cycle, or an invalid name or default.
     */
    ALPHA_API std::optional<visual_script_program>
    generate_visual_script(std::string_view text, std::string_view label, std::string& error);
} // namespace assets
