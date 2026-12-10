// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file env_query.hpp
 * @brief Environment queries at run time: a query asset
 *        (assets/env_query.hpp) run for a node, its candidates generated
 *        and tested over frames under a budget, and the best candidate, or
 *        the sorted list, handed to a callback.
 *
 * **Running.** @ref query_system::run starts a query for its owner (the
 * querier): it resolves the query's contexts at once — the querier's
 * position and forward axis, and each other name from the contexts the
 * request names or else the key of that name on the blackboard it hands
 * (the querier's behaviour tree's by default, or else its state tree's), a
 * vector or a node — and
 * queues it. The engine's @c env_queries system (runtime/engine.hpp)
 * updates the queue every frame of game time, after the behaviour trees:
 * each query in the order they were started generates its candidates, then
 * runs its tests one candidate at a time, at most
 * @ref query_system::tests_per_update tests in all an update (a generator
 * counts as one, whatever it makes), so a query over many candidates and
 * costly tests (rays, paths) spreads over frames. Once its tests are done
 * it scores what is left and calls its callback, outside any update of the
 * queue, so a callback may start another query. A query spread over frames
 * answers what it would have answered run at once
 * (@ref query_system::run_now) over the same world.
 *
 * **Cancelling.** A query whose owner is destroyed is dropped at the next
 * update without calling its callback, as is one @ref query_system::cancel
 * names; @ref query_system::cancel_all drops
 * every one (the engine does so before its Lua state closes).
 *
 * **The world.** A query reads the subsystems of its owner's scene
 * (runtime/engine_services.hpp): the physics world for its line-of-sight
 * and overlap tests, the navigation for its navmesh generator, its
 * projection onto the mesh and its path test, and the scene manager for
 * the nodes generator's scenes (the owner's scene alone without one). A
 * test whose subsystem the build or the scene lacks passes every candidate
 * with the value 1, warning once per query.
 *
 * **Tests on the job pool.** None: the physics and navigation queries a
 * query makes are main-thread-only, and the rest cost too little to hand
 * out; the budget is what keeps a query's cost per frame bounded.
 *
 * **Debug drawing.** In tools builds, with @ref query_system::set_debug_draw
 * on, each query that finishes draws its candidates for
 * @ref query_system::debug_draw_seconds: each that stood as a small sphere
 * from red (its lowest score) to green (its highest), the best one larger,
 * and each a test dropped as a grey cross.
 *
 * Owned by the engine (@c engine::queries, @c engine_services::queries) and
 * main-thread-only, as the scenes are. Lua runs a query through
 * @c ai.query, a behaviour tree through its built-in @c run_query task
 * (runtime/ai/behavior_tree.hpp).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <assets/env_query.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::ai
{
    struct blackboard;
    struct task;

    /** @brief A context a query measures from: a position, a forward axis and the node it is, if any. */
    struct query_context
    {
        /** @brief Where it is, in world space; doubles, so a query far from the world's origin measures as one near it.
         */
        core::math::dvec3 position{};
        /** @brief The forward axis (a @c direction test's reference); @c core::math::world_forward for a point. */
        core::math::vec3 forward{1.0f, 0.0f, 0.0f};
        /** @brief The node it stands for; its bodies are passed through by a line of sight from it. */
        node_handle node;
    };

    /** @brief One candidate a query answers. */
    struct query_item
    {
        /** @brief Where it is, in world space. */
        core::math::dvec3 position{};
        /** @brief The node a @c nodes generator made it from; empty for a point. */
        node_handle node;
        /** @brief Its score: the sum of the scoring tests' weighted, normalised values. */
        float score{0.0f};
    };

    /** @brief What a finished query answers. */
    struct query_result
    {
        /** @brief The best candidate, or every one standing from the best down (a sorted query); empty for none. */
        std::vector<query_item> items;
        /** @brief The candidates the generator made. */
        std::size_t candidates{0};
        /** @brief The tests run, a generator counted as one. */
        std::size_t tests_run{0};
        /** @brief The updates it took; 0 for one run at once. */
        std::size_t updates{0};
    };

    /** @brief What a query calls as it finishes. */
    using query_callback = std::function<void(const query_result& result)>;

    /** @brief A running query, 0 for none. */
    using query_id = std::uint64_t;

    /** @brief What @ref query_system::run starts. */
    struct query_request
    {
        /** @brief The query to run; a null one fails to start. */
        std::shared_ptr<const assets::env_query> query;
        /** @brief The node running it (the @c querier); a null one fails to start. */
        node* owner{nullptr};
        /**
         * @brief Where a context name finds its value when @ref contexts
         *        lacks it; @c nullptr for the owner's behaviour tree's, or
         *        else its state tree's.
         */
        const blackboard* board{nullptr};
        /** @brief Contexts by name, ahead of the blackboard's keys. */
        std::map<std::string, query_context, std::less<>> contexts;
    };

    /** @brief See the file notes. */
    struct ALPHA_API query_system
    {
        /** @brief The tests an update runs by default. */
        static constexpr int default_tests_per_update = 256;

        /** @brief Seconds a finished query's candidates stay drawn. */
        static constexpr float debug_draw_seconds = 2.0f;

        query_system();
        ~query_system();

        query_system(const query_system&) = delete;
        query_system& operator=(const query_system&) = delete;
        query_system(query_system&&) = delete;
        query_system& operator=(query_system&&) = delete;

        /**
         * @brief Starts @p request (see the file notes); @p done is called
         *        once it finishes. 0 when it cannot start: no query or owner,
         *        or a context the query names that resolves to nothing
         *        (warned).
         */
        query_id run(query_request request, query_callback done);

        /** @brief Runs @p request at once, with no budget; an empty result when it cannot start. */
        query_result run_now(query_request request);

        /** @brief Drops the query @p id without calling its callback; false when it is not running. */
        bool cancel(query_id id);

        /** @brief Drops every query; how many. */
        std::size_t cancel_all();

        /** @brief Whether the query @p id is still running. */
        bool running(query_id id) const;

        /** @brief The queries running. */
        std::size_t active() const noexcept;

        /**
         * @brief Runs up to @ref tests_per_update tests over the queue (at
         *        least one when a query waits), drops the queries whose
         *        owners are gone, then calls the callbacks of those that
         *        finished.
         */
        void update();

        /** @brief Sets the tests an update runs, at least 1. */
        void set_tests_per_update(int tests) noexcept;

        int tests_per_update() const noexcept;

        /** @brief Draws each finished query's candidates in tools builds (see the file notes). */
        void set_debug_draw(bool enabled) noexcept;

        bool debug_draw() const noexcept;

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };

    /**
     * @brief Loads the environment query the asset @p reference names: a
     *        GUID (32 hex digits) looked up in @p database, or else a VFS
     *        path, shared while held. Null, with @p error set when non-null,
     *        when it cannot be read or is not an environment query.
     */
    ALPHA_API std::shared_ptr<const assets::env_query> load_env_query(std::string_view reference,
                                                                      const assets::asset_database* database = nullptr,
                                                                      std::string* error = nullptr);

    /**
     * @brief The behaviour tree task @c run_query: runs the query its
     *        @c query argument names (a path or GUID) for the tree's node,
     *        its contexts read from the tree's blackboard, and writes the
     *        best candidate under its @c key argument (its node when it is
     *        one, else its position), succeeding; it fails when the query
     *        finds nothing, cannot load or start, or there is no query
     *        system. Stopping it cancels the query.
     */
    ALPHA_API std::unique_ptr<task> make_run_query_task();
} // namespace runtime::ai
