// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ai.hpp
 * @brief Behaviour trees: the tree asset, the component that runs one on a
 *        node, the blackboard, the tasks and conditions its leaves run and
 *        the live state a tool reads; state trees; utility scoring;
 *        environment queries; smart objects.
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
 * A @c .statetree.json asset (@c alpha::state_tree, read with
 * @c alpha::ai::load_state_tree) runs on a node through an
 * @c alpha::state_tree_component: a hierarchy of states, each entered
 * when its conditions hold, running its tasks (the behaviour trees'
 * leaves) and leaving by its transitions on success, failure, a
 * condition, an event (@c state_tree_component::send_event) or a delay.
 *
 * An environment query (@c alpha::env_query, a @c .envquery.json read with
 * @c alpha::ai::load_env_query) generates candidate points or nodes around
 * a context and filters and scores them; the engine's
 * @c alpha::ai::query_system (@c engine_services::queries) runs one for a
 * node over frames and hands the best candidate, or the sorted list, to a
 * callback, and a tree runs one with its built-in @c run_query task.
 *
 * Utility scoring (assets/utility.hpp, runtime/ai/utility.hpp) scores
 * options by considerations, each an input normalised over a range and
 * mapped through a response curve: a behaviour tree's
 * @c utility_selector runs its best child, and a state tree state with
 * @c "selection": @c "utility" selects its best child state, both with
 * hysteresis and a cooldown; a @c .utility.json asset of options, each
 * naming an action, reads as such a tree, which an
 * @c alpha::behavior_tree_component runs; game code scores options of its
 * own with @c alpha::ai::score_options and adds inputs with
 * @c alpha::ai::register_utility_input.
 *
 * A smart object (@c alpha::smart_object_component, with a
 * @c alpha::smart_object_slot_component on each of its slots' nodes)
 * offers agents actions; the engine's @c alpha::ai::smart_objects
 * (@c engine_services::smart_objects) finds, claims and releases its slots,
 * emitting an @c alpha::ai::smart_object_event on the event bus for each,
 * and a tree uses one with its built-in @c use_smart_object task.
 *
 * In tools builds the engine records what each agent did over the last
 * seconds of game time (@c alpha::ai::ai_recorder,
 * @c engine_services::ai_recorder), which a tool scrubs through and
 * @c --ai-record writes as the run ends; game code adds lines and shapes of
 * its own with @c alpha::ai::record_log and @c alpha::ai::record_shape.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <assets/behavior_tree.hpp>
#include <assets/env_query.hpp>
#include <assets/state_tree.hpp>
#include <assets/utility.hpp>
#include <assets/utility_asset.hpp>
#include <runtime/ai/ai_recorder.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/ai/state_tree.hpp>
#include <runtime/ai/utility.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/smart_object_component.hpp>
#include <runtime/components/state_tree_component.hpp>

namespace alpha
{
    using assets::behavior_node_type;
    using assets::behavior_tree;
    using assets::behavior_tree_node;
    using assets::behavior_tree_value;
    using assets::env_query;
    using assets::parse_behavior_tree;
    using assets::parse_env_query;
    using assets::parse_state_tree;
    using assets::parse_utility_asset;
    using assets::state_transition;
    using assets::state_transition_trigger;
    using assets::state_tree;
    using assets::state_tree_state;
    using assets::utility_consideration;
    using assets::utility_curve;
    using assets::utility_input;
    using assets::utility_option;
    using runtime::behavior_tree_component;
    using runtime::smart_object_component;
    using runtime::smart_object_slot_component;
    using runtime::state_tree_component;

    /// The AI runtime: tasks, conditions, the blackboard, the tree instances' live state and the queries.
    namespace ai = runtime::ai;
} // namespace alpha
