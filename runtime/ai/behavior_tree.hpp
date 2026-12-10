// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file behavior_tree.hpp
 * @brief Behaviour trees at run time: a tree instance per agent, ticked
 *        over the shared tree an asset describes, the tasks and conditions
 *        its leaves run, and the live state a tool reads.
 *
 * **Ticking.** A @ref tree_instance runs its tree (assets/behavior_tree.hpp
 * has the node types) from the root on every @ref tree_instance::tick, each
 * node answering @ref status::running, @ref status::success or
 * @ref status::failure. A node that answered running and is not reached on
 * a later tick (a selector chose a higher-priority child, a reactive
 * sequence's condition stopped holding, a timeout ran out, a parallel
 * finished) is stopped: its running task's @ref task::stop is called. A
 * tree that finishes starts again from the root on the next tick. What a
 * leaf asks of its own tree while it runs (a halt, a component's tree
 * replaced or disabled) waits for the tick to end.
 *
 * **Leaves.** A @c task leaf runs a @ref task: one the leaf names from the
 * registry (@ref register_task, which game modules add to; the built-in
 * ones below), or a Lua script's (runtime/scripting/lua_behavior.hpp has its
 * hooks). A @c condition leaf answers success or failure at once: a
 * registered @ref condition_function (@ref register_condition) or a Lua
 * script's @c check. Each leaf of each instance has its own task object,
 * made the first time it runs and kept, so a task holds state across ticks.
 *
 * **Built-in leaves.** Tasks: @c set (sets @c key to @c value), @c clear
 * (erases @c key), @c log (logs @c message each time it is reached, at trace
 * level, or at the @c level its argument names: @c debug, @c info or
 * @c warning, for a leaf a tree reaches once in a while, and hands it to the
 * engine's AI recorder as a line about the node,
 * runtime/ai/ai_recorder.hpp), @c run_query
 * (runs the environment query its @c query argument names and writes the
 * best candidate under @c key, runtime/ai/env_query.hpp),
 * @c use_smart_object (claims, walks to and uses a smart object's slot,
 * runtime/ai/smart_objects.hpp) and, with the
 * engine's physics,
 * @c move_to (walks the node's @c nav_agent to the position @c key names on
 * the blackboard, a vector or a node it follows, succeeding once it has
 * arrived and failing when the node has no agent or the key holds no
 * position; stopping it stops the agent). Conditions: @c is_set (@c key
 * holds something) and @c compare (@c key compared by @c op, one of
 * @c == @c != @c < @c <= @c > @c >=, with @c value). A leaf whose
 * arguments are missing, or a @c move_to on a node without an agent,
 * fails, warning once per leaf of each instance.
 *
 * **Utility.** A @c utility_selector scores each of its children on every
 * tick it is reached (runtime/ai/utility.hpp), chooses with a
 * @ref utility_selection (its hysteresis and cooldown), stops the child it
 * ran before when it chooses another, and runs the one it chose; it fails,
 * stopping a running child, when none scores above 0. Once the child it
 * runs finishes, its next choice is made afresh.
 *
 * **Live state.** @ref tree_instance::node_states gives each node's last
 * status, whether it is running, the tick it was last reached on and, for a
 * utility selector's children, the score it gave them;
 * @ref tree_instance::active_path the running nodes from the root down; and
 * @ref tree_instance::board the blackboard: what a tool (AlphaEditor's
 * behaviour tree view) reads to show the tree as it runs.
 *
 * Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <core/export.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/utility.hpp>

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
    /** @brief What a node answers when it is ticked; @c idle for a node not yet reached. */
    enum class status : std::uint8_t
    {
        idle,
        running,
        success,
        failure,
    };

    /** @brief The name of @p value: @c idle, @c running, @c success or @c failure. */
    ALPHA_API std::string_view status_name(status value) noexcept;

    struct tree_instance;
    struct state_tree_instance;

    /** @brief What a task or condition is handed when it runs. */
    struct ALPHA_API task_context
    {
        /** @brief The node whose tree runs it. */
        node& owner;
        /** @brief The tree's blackboard. */
        blackboard& board;
        /** @brief The leaf it runs for: its name, script and @c args. */
        const assets::behavior_tree_node& leaf;
        /** @brief The services of the owner's scene, or @c nullptr in a scene no engine made. */
        const engine_services* services;
        /** @brief Seconds of game time since the tree's last tick. */
        float delta_seconds;
        /** @brief The behaviour tree instance running it; @c nullptr for a state tree's task or evaluator. */
        tree_instance* tree{nullptr};
        /** @brief The state tree instance running it (runtime/ai/state_tree.hpp); @c nullptr for a behaviour tree's. */
        state_tree_instance* state_tree{nullptr};

        /** @brief The argument @p name of the leaf, or @c nullptr. */
        const assets::behavior_tree_value* arg(std::string_view name) const;

        /** @brief The string argument @p name, or @p fallback. */
        std::string arg_string(std::string_view name, std::string_view fallback = {}) const;

        /** @brief The number argument @p name, or @p fallback. */
        double arg_number(std::string_view name, double fallback = 0.0) const;
    };

    /**
     * @brief A task a @c task leaf runs (see the file notes): @ref start
     *        when the leaf is reached while not running, @ref update on each
     *        tick after while it answers running, @ref stop when it is
     *        stopped while running. A task that answers success or failure
     *        from @ref start or @ref update has finished and starts again
     *        the next time the leaf is reached.
     */
    struct ALPHA_API task
    {
        virtual ~task();

        /** @brief Starts the task; by default it answers @ref status::running, to be updated from the next tick. */
        virtual status start(task_context& context);

        /** @brief One tick of a running task. */
        virtual status update(task_context& context) = 0;

        /** @brief The task was stopped while running. */
        virtual void stop(task_context& context);
    };

    /** @brief Makes a task for a leaf; a null result makes the leaf fail. */
    using task_factory = std::function<std::unique_ptr<task>(const assets::behavior_tree_node& leaf)>;

    /** @brief A condition a @c condition leaf checks. */
    using condition_function = std::function<bool(task_context& context)>;

    /**
     * @brief The tasks and conditions leaves name, the built-in ones
     *        included, and the utility input functions considerations name:
     *        one per process, in the engine binary
     *        (@ref leaf_registry::instance).
     *
     * A game module library's registrations are its code: the application
     * drops them as it unloads the library (@ref forget), and a tree's task
     * made from them is halted and made again from the next build's before
     * a reload unloads the old one (@ref tree_instance::drop_tasks,
     * @c runtime::code_left_in_image).
     */
    struct ALPHA_API leaf_registry
    {
        /** @brief The registry. */
        static leaf_registry& instance();

        /** @brief Registers the task @p name, replacing one of that name. */
        void add_task(std::string name, task_factory factory);

        /** @brief Removes the task @p name; false when there is none. */
        bool remove_task(std::string_view name);

        /** @brief Registers the condition @p name, replacing one of that name. */
        void add_condition(std::string name, condition_function check);

        /** @brief Removes the condition @p name; false when there is none. */
        bool remove_condition(std::string_view name);

        bool has_task(std::string_view name) const;
        bool has_condition(std::string_view name) const;

        /** @brief The names of the registered tasks, the built-in ones included, in order. */
        std::vector<std::string> task_names() const;

        /** @brief The names of the registered conditions, the built-in ones included, in order. */
        std::vector<std::string> condition_names() const;

        /** @brief Registers the utility input function @p name (runtime/ai/utility.hpp), replacing one of that name. */
        void add_input(std::string name, utility_input_function function);

        /** @brief Removes the utility input function @p name; false when there is none. */
        bool remove_input(std::string_view name);

        bool has_input(std::string_view name) const;

        /** @brief The utility input function @p name, or @c nullptr. */
        const utility_input_function* find_input(std::string_view name) const;

        /**
         * @brief A task for @p leaf, a @c task or a @c condition leaf, from
         *        what is registered under its name; null when nothing is.
         */
        std::unique_ptr<task> make(const assets::behavior_tree_node& leaf) const;

        /**
         * @brief Removes every task and condition whose code @p in_image says
         *        lies in an image about to be unloaded (by the type of its
         *        callable, or a plain function's address); how many.
         */
        std::size_t forget(const std::function<bool(const void* address)>& in_image);

        /**
         * @brief Counts the changes to what is registered; a leaf whose name
         *        nothing was registered under tries again once it moves.
         */
        std::uint64_t generation() const noexcept;

        /** @brief Hands @p visit each registration's code (as @ref forget looks at it), with its name. */
        void visit_code(const std::function<void(const void* code, std::string_view holder)>& visit) const;

        leaf_registry();
        ~leaf_registry();
        leaf_registry(const leaf_registry&) = delete;
        leaf_registry& operator=(const leaf_registry&) = delete;
        leaf_registry(leaf_registry&&) = delete;
        leaf_registry& operator=(leaf_registry&&) = delete;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };

    /**
     * @brief Registers the task @p name, replacing one of that name; a leaf
     *        whose @c task names it runs a task @p factory makes.
     */
    ALPHA_API void register_task(std::string name, task_factory factory);

    /** @brief Removes the task @p name; false when there is none. */
    ALPHA_API bool unregister_task(std::string_view name);

    /** @brief Registers the condition @p name, replacing one of that name. */
    ALPHA_API void register_condition(std::string name, condition_function check);

    /** @brief Removes the condition @p name; false when there is none. */
    ALPHA_API bool unregister_condition(std::string_view name);

    /** @brief Whether a task named @p name is registered (the built-in ones included). */
    ALPHA_API bool has_task(std::string_view name);

    /** @brief Whether a condition named @p name is registered (the built-in ones included). */
    ALPHA_API bool has_condition(std::string_view name);

    /** @brief The names of the registered tasks (the built-in ones included), in order: what a tool offers a leaf. */
    ALPHA_API std::vector<std::string> task_names();

    /** @brief The names of the registered conditions (the built-in ones included), in order. */
    ALPHA_API std::vector<std::string> condition_names();

    /**
     * @brief Whether the code of @p made, a task a leaf runs, lies in the
     *        image @p in_image describes: its dynamic type, or for a
     *        registered condition the type of its callable.
     */
    ALPHA_API bool task_code_in_image(const task& made, const std::function<bool(const void* address)>& in_image);

    /** @brief The live state of one node of a running tree (see the file notes). */
    struct node_state
    {
        /** @brief What the node answered the last time it was reached. */
        status last{status::idle};
        /** @brief Whether it is running: reached on the last tick and answered running. */
        bool running{false};
        /** @brief The tick it was last reached on (@ref tree_instance::ticks), 0 for never. */
        std::uint64_t last_tick{0};
        /**
         * @brief The score its @c utility_selector gave it the last time it
         *        scored its children (runtime/ai/utility.hpp); negative for
         *        never, or a node no utility selector holds.
         */
        float score{-1.0f};
    };

    /** @brief See the file notes. */
    struct ALPHA_API tree_instance
    {
        /**
         * @brief An instance of @p tree, its blackboard holding the tree's
         *        defaults. Throws @c std::invalid_argument for a tree that is
         *        empty or not a tree: a child that does not come after its
         *        parent or is out of range, a node with two parents, a
         *        decorator without exactly one child, or a leaf or @c wait
         *        with children (assets::parse_behavior_tree gives none such;
         *        a tree built in code may).
         */
        explicit tree_instance(std::shared_ptr<const assets::behavior_tree> tree);
        ~tree_instance();

        tree_instance(const tree_instance&) = delete;
        tree_instance& operator=(const tree_instance&) = delete;
        tree_instance(tree_instance&&) = delete;
        tree_instance& operator=(tree_instance&&) = delete;

        /**
         * @brief Ticks the tree once for @p owner, @p delta_seconds after the
         *        last tick; what the root answered.
         */
        status tick(node& owner, const engine_services* services, float delta_seconds);

        /**
         * @brief Stops every running node, so the next tick starts from the
         *        root; the blackboard stays. Asked for while the tree ticks or
         *        halts (by a leaf), it happens as that tick ends.
         */
        void halt(node& owner, const engine_services* services);

        /**
         * @brief Whether a tick or a halt is running: what a leaf asks for
         *        then waits for it to end (@ref halt; a component's tree
         *        replaced). A tick asked for then does nothing.
         */
        bool busy() const noexcept;

        /**
         * @brief Halts the tree when one of its leaves runs a task whose code
         *        @p in_image says lies in an image about to be unloaded
         *        (@ref task_code_in_image), while that code is still loaded,
         *        and drops those tasks, made again from the registry the next
         *        time their leaves run. How many it dropped; none while
         *        @ref busy.
         */
        std::size_t drop_tasks(node& owner,
                               const engine_services* services,
                               const std::function<bool(const void* address)>& in_image);

        /** @brief Whether a leaf runs a task whose code @p in_image says lies in that image. */
        bool holds_code(const std::function<bool(const void* address)>& in_image) const;

        /** @brief The tree it runs. */
        const assets::behavior_tree& tree() const noexcept;

        /** @brief The tree it runs, shared. */
        const std::shared_ptr<const assets::behavior_tree>& shared_tree() const noexcept;

        /** @brief The blackboard. */
        blackboard& board() noexcept;
        const blackboard& board() const noexcept;

        /** @brief Each node's live state, indexed as @ref assets::behavior_tree::nodes. */
        std::span<const node_state> node_states() const noexcept;

        /** @brief The running nodes from the root down, by index; empty when nothing runs. */
        std::vector<std::uint32_t> active_path() const;

        /** @brief What the root answered on the last tick. */
        status last_status() const noexcept;

        /** @brief The ticks so far. */
        std::uint64_t ticks() const noexcept;

        /** @brief Seconds of game time ticked so far. */
        double elapsed_seconds() const noexcept;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };

    /**
     * @brief @p tree, shared by a pointer made in the engine: how a game
     *        module shares a tree it builds in code. A @c std::shared_ptr
     *        made in a module library's code (@c std::make_shared) is
     *        released by that code, which a reload of the library unloads,
     *        so a reload refuses to unload a library whose pointer a
     *        component still holds (@c runtime::code_left_in_image).
     */
    ALPHA_API std::shared_ptr<const assets::behavior_tree> share_tree(assets::behavior_tree tree);

    /**
     * @brief Loads the behaviour tree the asset @p reference names: a GUID
     *        (32 hex digits) looked up in @p database, or else a VFS path,
     *        shared while held; a utility asset (@c .utility.json,
     *        assets/utility_asset.hpp) reads as the tree that runs it. Null, with @p error set when non-null, when
     *        it cannot be read or is not a behaviour tree.
     *
     * A tree is read once while anything holds it: a change to its file
     * reaches the trees loaded after every holder has let go (a scene loaded
     * again), not the instances running it.
     */
    ALPHA_API std::shared_ptr<const assets::behavior_tree> load_behavior_tree(
        std::string_view reference, const assets::asset_database* database = nullptr, std::string* error = nullptr);
} // namespace runtime::ai
