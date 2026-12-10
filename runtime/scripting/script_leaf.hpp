// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file script_leaf.hpp
 * @brief Behaviour tree leaves written in Lua: a @c task or @c condition
 *        leaf that names a @c script (assets/behavior_tree.hpp), which a
 *        state tree's tasks, conditions and evaluators are as well
 *        (assets/state_tree.hpp).
 *
 * The script returns a table, as a behaviour's does; each leaf of each tree
 * instance gets a @c self of its own over it (with the script's declared
 * properties), kept while the instance lives, so it holds state across
 * ticks. A task's hooks: @c start(self, ctx) when the leaf is reached,
 * @c update(self, dt, ctx) on each tick after while it runs, and
 * @c stop(self, ctx) when it is stopped while running; @c start and
 * @c update answer @c "running", @c "success" or @c "failure" (or @c true
 * for success, @c false for failure); without @c start the task runs from
 * its first @c update, and without @c update it succeeds once started. A
 * condition's hook: @c check(self, ctx), @c true or @c false (or
 * @c "success" or @c "failure"; @c nil is false). @c ctx holds the
 * owner's @c node, the tree's @c blackboard (@c get, @c set, @c has,
 * @c clear) and the leaf's @c args.
 *
 * A hook that raises an error, or answers something else, is logged and
 * makes the leaf fail; the hook's lookup and the making of @c ctx run in
 * the same protected call, so a leaf fails rather than throw. A leaf is one
 * of its script's users (@c scripting::script_user): when the script
 * reloads (hot reload in tools builds), the leaf is re-bound as a behaviour
 * is — its error forgotten, its properties following the new declaration,
 * a leaf whose script had not loaded given its @c self — and when the
 * script host goes down it lets go of the Lua state and fails from then on.
 * A leaf whose script does not load fails until it does.
 */

#pragma once

#include <memory>
#include <string>

#include <assets/behavior_tree.hpp>
#include <runtime/ai/behavior_tree.hpp>

namespace runtime
{
    struct engine_services;
} // namespace runtime

namespace runtime::scripting
{
    /**
     * @brief The task @p leaf's script runs, as a @p condition leaf or a
     *        task leaf, on the script host of @p services; null, with
     *        @p error set, without a script host.
     */
    std::unique_ptr<ai::task> make_script_leaf(const engine_services* services,
                                               const assets::behavior_tree_node& leaf,
                                               bool condition,
                                               std::string& error);
} // namespace runtime::scripting
