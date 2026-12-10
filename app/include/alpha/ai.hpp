// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ai.hpp
 * @brief Behaviour trees: the tree asset, the component that runs one on a
 *        node, the blackboard, the tasks and conditions its leaves run and
 *        the live state a tool reads; environment queries.
 *
 * A @c .btree.json asset (@c alpha::behavior_tree, read with
 * @c alpha::ai::load_behavior_tree) runs on a node through an
 * @c alpha::behavior_tree_component, which the engine ticks every frame of
 * game time. A game module adds its own leaves with
 * @c alpha::ai::register_task (a @c alpha::ai::task) and
 * @c alpha::ai::register_condition; scripts write leaves in Lua. A game
 * module library's leaves are its code: they go as it unloads, so it
 * registers them as it loads (in a @c REFLECT_TYPES() block, which runs as
 * each build loads), and a reload brings the next build's; a tree it
 * builds in code it shares through the engine (@c alpha::ai::share_tree).
 *
 * An environment query (@c alpha::env_query, a @c .envquery.json read with
 * @c alpha::ai::load_env_query) generates candidate points or nodes around
 * a context and filters and scores them; the engine's
 * @c alpha::ai::query_system (@c engine_services::queries) runs one for a
 * node over frames and hands the best candidate, or the sorted list, to a
 * callback, and a tree runs one with its built-in @c run_query task.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <assets/behavior_tree.hpp>
#include <assets/env_query.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/components/behavior_tree_component.hpp>

namespace alpha
{
    using assets::behavior_node_type;
    using assets::behavior_tree;
    using assets::behavior_tree_node;
    using assets::behavior_tree_value;
    using assets::env_query;
    using assets::parse_behavior_tree;
    using assets::parse_env_query;
    using runtime::behavior_tree_component;

    /// The behaviour tree runtime: tasks, conditions, the blackboard and the tree instance's live state.
    namespace ai = runtime::ai;
} // namespace alpha
