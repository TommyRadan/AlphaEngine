// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file state_tree.hpp
 * @brief State trees at run time: an instance per agent over the shared
 *        tree an asset describes (assets/state_tree.hpp), with the active
 *        path of states it is in, the events sent to it and the live state
 *        a tool reads.
 *
 * **Selecting.** A tree with no active state selects from its root on its
 * next tick: a state is selected when its enter conditions all hold, and
 * then, when it has children, the first child that can be selected is, and
 * so on down to a state with no children; a state with children none of
 * which can be selected is not selected. The states from the root down to
 * that leaf state are the active path, and they are entered root first. A
 * root that cannot be selected leaves the tree with no active state, to
 * try again on the next tick.
 *
 * **Ticking.** Every tick first runs the evaluators (task leaves, each
 * started again once it finishes), then the tasks of the active states
 * from the root down that are still running, then the transitions of the
 * active states, the leaf's first and each state's in order, and takes the
 * first that fires (one a tick): @c success once every task of its state
 * has succeeded, @c failure once one has failed, @c condition while its
 * condition holds, @c event when the event it names was sent before the
 * tick, @c delay once its state has been active its seconds. A transition
 * selects from its target, the target's ancestors kept: a target that
 * cannot be selected leaves the transition untaken and the next one is
 * tried. The states of the old path the new one does not share are exited
 * leaf first (each running task stopped, @ref task::stop), and the new
 * path's states entered from the top down (each task started,
 * @ref task::start); a transition to an active state exits and enters it
 * and its active descendants again. A state whose tasks have all finished
 * and that no transition takes stays active, its tasks idle.
 *
 * **Utility.** A state that selects by utility (assets/state_tree.hpp)
 * scores its children (runtime/ai/utility.hpp) as it is selected and
 * selects the one its @ref utility_selection chooses, else the next best
 * scoring above 0 that can be selected, choosing afresh when it was not
 * active. On every tick no transition is taken in, each such state on the
 * active path, the topmost first, scores its children again and moves to
 * the one it now chooses (the hysteresis and cooldown held against the
 * active child), as a transition to it; it keeps the active child when
 * none scores above 0 or the chosen one cannot be selected.
 *
 * **Leaves.** Tasks, conditions and evaluators are the behaviour trees'
 * (runtime/ai/behavior_tree.hpp): registered in C++ or written in Lua,
 * handed a @ref task_context whose @c state_tree is this instance and
 * whose @c tree is null. Each leaf of each instance has its own task
 * object, kept across ticks.
 *
 * **Events** sent with @ref state_tree_instance::send_event wait for the
 * next tick, which sees them and then forgets them; one sent while a tick
 * runs waits for the tick after.
 *
 * **Live state.** @ref state_tree_instance::active_path,
 * @ref state_tree_instance::state_seconds, @ref state_tree_instance::state_scores and the blackboard are what a
 * tool (AlphaEditor's state tree view) reads.
 *
 * What a leaf asks of its own tree while it ticks (a stop) waits for the
 * tick to end. Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/state_tree.hpp>
#include <core/export.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace runtime
{
    struct engine_services;
    struct node;
} // namespace runtime

namespace runtime::ai
{
    /** @brief See the file notes. */
    struct ALPHA_API state_tree_instance
    {
        /**
         * @brief An instance of @p tree, its blackboard holding the tree's
         *        defaults. Throws @c std::invalid_argument for a tree with no
         *        states (assets::parse_state_tree gives none such; a tree
         *        built in code may).
         */
        explicit state_tree_instance(std::shared_ptr<const assets::state_tree> tree);
        ~state_tree_instance();

        state_tree_instance(const state_tree_instance&) = delete;
        state_tree_instance& operator=(const state_tree_instance&) = delete;
        state_tree_instance(state_tree_instance&&) = delete;
        state_tree_instance& operator=(state_tree_instance&&) = delete;

        /** @brief Ticks the tree once for @p owner, @p delta_seconds after the last tick (see the file notes). */
        void tick(node& owner, const engine_services* services, float delta_seconds);

        /**
         * @brief Exits every active state, leaf first, and stops the
         *        evaluators, so the next tick selects from the root; the
         *        blackboard stays. Asked for while the tree ticks (by a leaf),
         *        it happens as that tick ends.
         */
        void stop(node& owner, const engine_services* services);

        /** @brief Sends the event @p name, which the next tick's transitions see. */
        void send_event(std::string name);

        /** @brief Whether a tick or a stop is running. */
        bool busy() const noexcept;

        /**
         * @brief Stops the tree when one of its leaves runs a task whose code
         *        @p in_image says lies in an image about to be unloaded
         *        (@ref task_code_in_image), and drops those tasks, made again
         *        from the registry when they next run. How many it dropped;
         *        none while @ref busy.
         */
        std::size_t drop_tasks(node& owner,
                               const engine_services* services,
                               const std::function<bool(const void* address)>& in_image);

        /** @brief Whether a leaf runs a task whose code @p in_image says lies in that image. */
        bool holds_code(const std::function<bool(const void* address)>& in_image) const;

        /** @brief The tree it runs. */
        const assets::state_tree& tree() const noexcept;

        /** @brief The tree it runs, shared. */
        const std::shared_ptr<const assets::state_tree>& shared_tree() const noexcept;

        /** @brief The blackboard. */
        blackboard& board() noexcept;
        const blackboard& board() const noexcept;

        /** @brief The active states from the root down, by index in the tree's states; empty when none is. */
        std::span<const std::uint32_t> active_path() const noexcept;

        /**
         * @brief Each state's score as the child of a state that selects by
         *        utility, the last time it was scored, indexed as
         *        @ref assets::state_tree::states; negative for never.
         */
        std::span<const float> state_scores() const noexcept;

        /** @brief The name of the active leaf state; empty when none is active. */
        std::string_view active_state() const noexcept;

        /** @brief Whether the state named @p name is on the active path. */
        bool is_active(std::string_view name) const noexcept;

        /** @brief Seconds of game time the active leaf state has been active; 0 when none is. */
        double state_seconds() const noexcept;

        /** @brief The transitions taken so far. */
        std::uint64_t transitions() const noexcept;

        /** @brief The ticks so far. */
        std::uint64_t ticks() const noexcept;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };

    /**
     * @brief @p tree, shared by a pointer made in the engine: how a game
     *        module shares a state tree it builds in code (see
     *        @ref share_tree).
     */
    ALPHA_API std::shared_ptr<const assets::state_tree> share_state_tree(assets::state_tree tree);

    /**
     * @brief Loads the state tree the asset @p reference names: a GUID (32
     *        hex digits) looked up in @p database, or else a VFS path,
     *        shared while held. Null, with @p error set when non-null, when
     *        it cannot be read or is not a state tree.
     */
    ALPHA_API std::shared_ptr<const assets::state_tree> load_state_tree(
        std::string_view reference, const assets::asset_database* database = nullptr, std::string* error = nullptr);
} // namespace runtime::ai
