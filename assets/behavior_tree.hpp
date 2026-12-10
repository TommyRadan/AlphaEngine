// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file behavior_tree.hpp
 * @brief Behaviour tree assets: a tree of composites, decorators and
 *        leaves, and the blackboard it starts from, as plain data read from
 *        a @c .btree.json file.
 *
 * A behaviour tree file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.behavior_tree",
 *     "version": 1,
 *     "blackboard": { "alert": false, "patrol_index": 0, "home": [0, 0, 0] },
 *     "root": {
 *         "type": "selector",
 *         "children": [
 *             { "type": "reactive_sequence", "name": "chase", "children": [
 *                 { "type": "condition", "condition": "is_set", "args": { "key": "target" } },
 *                 { "type": "task", "task": "move_to", "args": { "key": "target" } }
 *             ] },
 *             { "type": "task", "script": "scripts/ai/patrol.lua" }
 *         ]
 *     }
 * }
 * @endcode
 *
 * **Nodes.** Every node is an object with a @c type and an optional
 * @c name, which labels it in the live state a tool reads:
 * - composites hold @c children (one or more): @c sequence (runs its
 *   children in order until one fails, resuming at the running one),
 *   @c reactive_sequence (as @c sequence, but checks the children before
 *   the running one again on every tick, so a condition that stops holding
 *   stops it), @c selector (tries its children in order until one does not
 *   fail, on every tick, so a higher-priority child that starts to succeed
 *   or run stops the lower one) and @c parallel (ticks every child; with
 *   @c "success": @c "all", the default, it succeeds once every child has
 *   and fails once one has, with @c "one" the other way round) and
 *   @c utility_selector (scores its children by the @c "utility" object
 *   each carries, assets/utility.hpp, on every tick and runs the best one
 *   that scores above 0, failing when none does; a rival takes the running
 *   child's place only once it leads by more than its @c hysteresis, 0 by
 *   default, and not within @c cooldown seconds, 0 by default, of the
 *   running child's choice; it answers what the child it runs answers);
 * - decorators hold one @c child: @c inverter (swaps success and
 *   failure), @c succeeder (turns failure into success), @c repeat (runs its
 *   child @c count times, 0 for ever, failing when it fails), @c cooldown
 *   (fails for @c seconds after its child finishes) and @c timeout (fails,
 *   stopping its child, when it runs longer than @c seconds);
 * - leaves: @c wait (runs for @c seconds), @c task and @c condition, each
 *   naming a registered C++ task or condition (@c "task" / @c "condition")
 *   or a Lua script (@c "script"), with @c args.
 *
 * Any node may carry a @c "utility" object; only a @c utility_selector's
 * children are scored by it (one without scores its weight, 1).
 *
 * **Values.** A blackboard default and an argument is a boolean, a number,
 * a string or an array of three numbers (a vector). A key the format does
 * not list is a warning; a value of the wrong kind, a node without the
 * children, child, name or script its type needs, more than
 * @ref max_behavior_tree_nodes nodes or a tree deeper than
 * @ref max_behavior_tree_depth is an error.
 *
 * The asset database claims the file by its @c .btree.json extension (the
 * @c behavior_tree importer, assets/asset_database.hpp), and the cook step
 * checks it with @ref parse_behavior_tree and copies it as it is
 * (assets/cook.hpp). The runtime is runtime/ai/behavior_tree.hpp.
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <assets/utility.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The format name a behaviour tree file carries. */
    inline constexpr std::string_view behavior_tree_format = "alphaengine.behavior_tree";

    /** @brief The version of the behaviour tree file this build reads. */
    inline constexpr int behavior_tree_version = 1;

    /** @brief The most nodes a tree holds. */
    inline constexpr std::size_t max_behavior_tree_nodes = 4096;

    /** @brief The deepest a tree nests, the root at depth 1. */
    inline constexpr int max_behavior_tree_depth = 64;

    /** @brief A blackboard default or an argument: nothing, a boolean, a number, a string or a vector. */
    using behavior_tree_value = std::variant<std::monostate, bool, double, std::string, core::math::vec3>;

    /** @brief What a node of a tree does (see the file notes). */
    enum class behavior_node_type : std::uint8_t
    {
        sequence,
        reactive_sequence,
        selector,
        parallel,
        utility_selector,
        inverter,
        succeeder,
        repeat,
        cooldown,
        timeout,
        wait,
        task,
        condition,
    };

    /** @brief The name of @p type in a file. */
    ALPHA_API std::string_view behavior_node_type_name(behavior_node_type type) noexcept;

    /** @brief Whether nodes of @p type hold children (a composite). */
    inline bool is_composite(behavior_node_type type) noexcept
    {
        return type <= behavior_node_type::utility_selector;
    }

    /** @brief Whether nodes of @p type hold one child (a decorator). */
    inline bool is_decorator(behavior_node_type type) noexcept
    {
        return type >= behavior_node_type::inverter && type <= behavior_node_type::timeout;
    }

    /** @brief One node of a tree. */
    struct behavior_tree_node
    {
        behavior_node_type type{behavior_node_type::sequence};
        /** @brief The node's label; empty for none. */
        std::string name;
        /** @brief A task or condition leaf's registered name; empty when it names a script. */
        std::string leaf;
        /** @brief A task or condition leaf's Lua script (a VFS path); empty when it names a registered one. */
        std::string script;
        /** @brief A leaf's arguments, by name. */
        std::map<std::string, behavior_tree_value, std::less<>> args;
        /** @brief The indices of the node's children in @ref behavior_tree::nodes, in order. */
        std::vector<std::uint32_t> children;
        /** @brief A @c repeat's count, 0 for ever. */
        int count{0};
        /** @brief A @c wait's, @c cooldown's or @c timeout's seconds, or a @c utility_selector's cooldown. */
        float seconds{0.0f};
        /** @brief Whether a @c parallel succeeds once every child has (else once one has). */
        bool parallel_all{true};
        /** @brief How far a rival must lead a @c utility_selector's running child to take its place. */
        float hysteresis{0.0f};
        /** @brief What scores the node as a child of a @c utility_selector (assets/utility.hpp). */
        utility_option utility;
    };

    /** @brief A behaviour tree: its nodes, the root first, and its blackboard's defaults. */
    struct behavior_tree
    {
        /** @brief Every node, the root at index 0, each node's children after it. */
        std::vector<behavior_tree_node> nodes;
        /** @brief The blackboard's keys and their values as the tree starts. */
        std::map<std::string, behavior_tree_value, std::less<>> blackboard;
    };

    /**
     * @brief Reads a behaviour tree file's text (see the file notes);
     *        @c std::nullopt with @p error set when non-null on an error.
     *        @p label names the file in the warnings logged.
     */
    ALPHA_API std::optional<behavior_tree>
    parse_behavior_tree(std::string_view text, std::string_view label, std::string* error = nullptr);
} // namespace assets
