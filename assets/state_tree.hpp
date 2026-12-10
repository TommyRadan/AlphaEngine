// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file state_tree.hpp
 * @brief State tree assets: a hierarchy of states, each with the
 *        conditions to enter it, the tasks it runs and the transitions out
 *        of it, the evaluators that fill the blackboard and the blackboard's
 *        defaults, as plain data read from a @c .statetree.json file.
 *
 * A state tree file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.state_tree",
 *     "version": 1,
 *     "blackboard": { "mode": "idle" },
 *     "evaluators": [ { "script": "scripts/ai/threat.lua" } ],
 *     "root": {
 *         "name": "sentry",
 *         "children": [
 *             { "name": "attack",
 *               "conditions": [ { "condition": "is_set", "args": { "key": "target" } } ],
 *               "tasks": [ { "task": "set", "args": { "key": "mode", "value": "attack" } } ],
 *               "transitions": [ { "on": "event", "event": "target_lost", "to": "alert" } ] },
 *             { "name": "alert",
 *               "transitions": [ { "on": "delay", "seconds": 3, "to": "idle" } ] },
 *             { "name": "idle" }
 *         ]
 *     }
 * }
 * @endcode
 *
 * **States.** Every state is an object with a @c name, unique in the
 * tree, and optionally @c conditions (condition leaves that must all hold
 * to enter it), @c tasks (task leaves it runs while it is active),
 * @c transitions and @c children (states). A leaf here is a behaviour
 * tree leaf (assets/behavior_tree.hpp) without its @c type: an object
 * naming a registered task or condition (@c "task" / @c "condition") or a
 * Lua script (@c "script"), with @c args; the tasks and conditions are the
 * behaviour trees' (runtime/ai/behavior_tree.hpp).
 *
 * **Utility.** A state with @c "selection": @c "utility" (else
 * @c "order", the first child that can be selected) scores its children
 * by the @c "utility" object each carries (assets/utility.hpp) and selects
 * the best that scores above 0 and can be selected, keeping the active
 * child until a rival leads it by more than its @c hysteresis (0 by
 * default) and not within @c cooldown seconds (0 by default) of its choice
 * (runtime/ai/state_tree.hpp).
 *
 * **Transitions.** Each is an object with @c on, what fires it, and @c to,
 * the name of the state it goes to: @c "success" (every task of its state
 * succeeded), @c "failure" (a task of its state failed), @c "condition"
 * (its @c condition, a condition leaf, holds), @c "event" (the event its
 * @c event names was sent to the tree) or @c "delay" (its state has been
 * active @c seconds).
 *
 * **Evaluators** (@c evaluators, task leaves) run on every tick before the
 * states, to fill the blackboard the states' conditions read.
 *
 * **Values.** A blackboard default and an argument is a boolean, a number,
 * a string or an array of three numbers, as a behaviour tree's. A key the
 * format does not list is a warning; a value of the wrong kind, a state
 * without a name or with one another state has, a transition to a state
 * the tree lacks or without what its trigger needs, more than
 * @ref max_state_tree_states states or a tree deeper than
 * @ref max_state_tree_depth is an error.
 *
 * The asset database claims the file by its @c .statetree.json extension
 * (the @c state_tree importer, assets/asset_database.hpp), and the cook
 * step checks it with @ref parse_state_tree and copies it as it is
 * (assets/cook.hpp). The runtime is runtime/ai/state_tree.hpp.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <assets/utility.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The format name a state tree file carries. */
    inline constexpr std::string_view state_tree_format = "alphaengine.state_tree";

    /** @brief The version of the state tree file this build reads. */
    inline constexpr int state_tree_version = 1;

    /** @brief The most states a tree holds. */
    inline constexpr std::size_t max_state_tree_states = 1024;

    /** @brief The deepest a tree nests, the root at depth 1. */
    inline constexpr int max_state_tree_depth = 32;

    /** @brief The index of no state (the root's parent). */
    inline constexpr std::uint32_t no_state = 0xffffffffu;

    /** @brief What fires a transition (see the file notes). */
    enum class state_transition_trigger : std::uint8_t
    {
        success,
        failure,
        condition,
        event,
        delay,
    };

    /** @brief The name of @p trigger in a file. */
    ALPHA_API std::string_view state_transition_trigger_name(state_transition_trigger trigger) noexcept;

    /** @brief A transition out of a state. */
    struct state_transition
    {
        state_transition_trigger trigger{state_transition_trigger::success};
        /** @brief The index of the state it goes to in @ref state_tree::states. */
        std::uint32_t target{0};
        /** @brief A @c condition transition's condition leaf. */
        behavior_tree_node condition;
        /** @brief An @c event transition's event. */
        std::string event;
        /** @brief A @c delay transition's seconds. */
        float seconds{0.0f};
    };

    /** @brief One state of a tree. */
    struct state_tree_state
    {
        std::string name;
        /** @brief Its parent's index, @ref no_state for the root. */
        std::uint32_t parent{no_state};
        /** @brief Its children's indices in @ref state_tree::states, in order. */
        std::vector<std::uint32_t> children;
        /** @brief The condition leaves that must hold to enter it. */
        std::vector<behavior_tree_node> conditions;
        /** @brief The task leaves it runs while active. */
        std::vector<behavior_tree_node> tasks;
        /** @brief Its transitions, in the order they are checked. */
        std::vector<state_transition> transitions;
        /** @brief Whether it selects among its children by utility, else the first that can be selected. */
        bool utility_selection{false};
        /** @brief How far a rival child must lead the active one to take its place, selecting by utility. */
        float hysteresis{0.0f};
        /** @brief The seconds a child chosen by utility is held. */
        float cooldown{0.0f};
        /** @brief What scores it as the child of a state that selects by utility (assets/utility.hpp). */
        utility_option utility;
    };

    /** @brief A state tree: its states, the root first, its evaluators and its blackboard's defaults. */
    struct state_tree
    {
        /** @brief Every state, the root at index 0, each state's children after it. */
        std::vector<state_tree_state> states;
        /** @brief The task leaves run before the states on every tick. */
        std::vector<behavior_tree_node> evaluators;
        /** @brief The blackboard's keys and their values as the tree starts. */
        std::map<std::string, behavior_tree_value, std::less<>> blackboard;

        /** @brief The index of the state named @p name, or @ref no_state. */
        std::uint32_t find(std::string_view name) const noexcept
        {
            for (std::size_t index = 0; index < states.size(); ++index)
            {
                if (states[index].name == name)
                {
                    return static_cast<std::uint32_t>(index);
                }
            }
            return no_state;
        }
    };

    /**
     * @brief Reads a state tree file's text (see the file notes);
     *        @c std::nullopt with @p error set when non-null on an error.
     *        @p label names the file in the warnings logged.
     */
    ALPHA_API std::optional<state_tree>
    parse_state_tree(std::string_view text, std::string_view label, std::string* error = nullptr);
} // namespace assets
