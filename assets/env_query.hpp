// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file env_query.hpp
 * @brief Environment query assets: how an AI generates candidate points or
 *        nodes around a context, the tests that filter and score them, and
 *        what the query answers, as plain data read from a
 *        @c .envquery.json file.
 *
 * An environment query file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.env_query",
 *     "version": 1,
 *     "generator": { "type": "navmesh", "around": "last_seen", "radius": 4, "count": 24, "seed": 7 },
 *     "tests": [
 *         { "type": "path", "from": "querier", "score": { "weight": 1, "prefer": "low" } },
 *         { "type": "line_of_sight", "from": "querier", "filter": false },
 *         { "type": "distance", "to": "last_seen", "filter": { "max": 3 } }
 *     ],
 *     "result": "best"
 * }
 * @endcode
 *
 * **Contexts.** A generator is placed @c around a context, and a test
 * measures from or to one: @c "querier", the node that runs the query
 * (the default), or any other name, which the runtime resolves to a
 * position (and the forward axis of a node) from what the caller hands it:
 * a named context, or the key of that name on the querier's blackboard (a
 * vector or a node).
 *
 * **Generators** (@c generator, an object with a @c type):
 * - @c grid: the points of a square grid in the context's horizontal
 *   plane, @c extent metres from it each way, @c spacing apart;
 * - @c rings: @c rings circles around the context, out to @c radius at
 *   even steps, each of @c points_per_ring points;
 * - @c navmesh: @c count points of the navigation mesh within @c radius of
 *   the context, reachable over the mesh from the point of it nearest the
 *   context, drawn from @c seed (with the engine's physics, whose
 *   navigation holds the mesh);
 * - @c nodes: the active nodes of the enabled scenes that carry the
 *   registered component @c component, within @c radius of the context
 *   (every one for 0), each candidate at its node's position;
 * - @c smart_objects: the slots of smart objects free to claim that offer
 *   the @c action (any for none) and carry every one of the @c tags
 *   (comma-separated), within @c radius of the context (every one for 0),
 *   each candidate at its slot's node (runtime/ai/smart_objects.hpp).
 *
 * A @c grid's or @c rings' points are moved onto the navigation mesh, and
 * those it does not reach dropped, with @c "project_to_navmesh": true.
 *
 * **Tests** (@c tests, run in order over the candidates still standing):
 * - @c distance from the candidate to the context @c to (metres);
 * - @c path: the length of the path over the navigation mesh from the
 *   context @c from to the candidate (metres); a candidate it cannot reach
 *   (no path, or one that ends more than @c tolerance from it, 0.5 by
 *   default) is dropped;
 * - @c direction: the cosine of the angle between the way from the context
 *   @c from to the candidate and @c from's forward axis, or the way from
 *   @c from to the context @c toward when it names one (-1 to 1);
 * - @c line_of_sight: whether a physics ray from @c height above the
 *   context @c from (1.6 by default) to @c target_height above the
 *   candidate (1.0) is clear, passing through the bodies of @c from's node
 *   and the candidate's node (1 for clear, 0 for blocked);
 * - @c overlap: whether a sphere of @c radius (0.5) @c height above the
 *   candidate (1.0) touches a body other than the querier's or the
 *   candidate's node (1 for touching, 0 for free).
 *
 * The last two need the engine's physics and the first two's navigation
 * does too; without them the test passes every candidate with the value 1
 * (warning once per query). Each test has a @c filter, a @c score or both.
 * A @c filter on a measure is an object of a @c min and / or a @c max the
 * value must lie within; on @c line_of_sight and @c overlap it is the
 * boolean the value must be. A @c score is an object: its @c weight (1 by
 * default), whether it @c prefer s a @c "high" (the default) or a
 * @c "low" value, and its normalisation: @c "range" (the default) maps the
 * lowest value among the candidates standing to 0 and the highest to 1
 * (every one to 1 when they are equal); @c "fixed" maps @c min to 0 and
 * @c max to 1, clamped. A candidate's score is the sum of each scoring
 * test's weight times its normalised value, turned over (1 - value) where
 * it prefers low.
 *
 * **Result:** @c "best", the default, the highest-scoring candidate, or
 * @c "sorted", every candidate standing from the highest score to the
 * lowest, at most @c max_results of them (all for 0); equal scores keep
 * the order they were generated in.
 *
 * A key the format does not list is a warning; a value of the wrong kind,
 * a generator or test of a type it does not list, a test with neither a
 * filter nor a score, or a generator that would make more than
 * @ref max_env_query_candidates candidates is an error.
 *
 * The asset database claims the file by its @c .envquery.json extension
 * (the @c env_query importer, assets/asset_database.hpp), and the cook step
 * checks it with @ref parse_env_query and copies it as it is
 * (assets/cook.hpp). The runtime is runtime/ai/env_query.hpp.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The format name an environment query file carries. */
    inline constexpr std::string_view env_query_format = "alphaengine.env_query";

    /** @brief The version of the environment query file this build reads. */
    inline constexpr int env_query_version = 1;

    /** @brief The most candidates a generator makes. */
    inline constexpr std::size_t max_env_query_candidates = 4096;

    /** @brief The most tests a query runs. */
    inline constexpr std::size_t max_env_query_tests = 32;

    /** @brief The context that names the node running a query. */
    inline constexpr std::string_view env_query_querier = "querier";

    /** @brief How a query generates its candidates (see the file notes). */
    enum class env_generator_type : std::uint8_t
    {
        grid,
        rings,
        navmesh,
        nodes,
        smart_objects,
    };

    /** @brief The candidates' generator. */
    struct env_generator
    {
        env_generator_type type{env_generator_type::grid};
        /** @brief The context it is placed around. */
        std::string around{env_query_querier};
        /** @brief A grid's half size, in metres. */
        float extent{10.0f};
        /** @brief A grid's spacing, in metres. */
        float spacing{2.0f};
        /** @brief A @c rings' or @c navmesh's outer radius, or a @c nodes' search radius (0 for every one). */
        float radius{10.0f};
        /** @brief A @c rings' circles. */
        int rings{2};
        /** @brief Points on each of a @c rings' circles. */
        int points_per_ring{8};
        /** @brief Points a @c navmesh generator draws. */
        int count{32};
        /** @brief What a @c navmesh generator draws its points from. */
        std::uint32_t seed{1};
        /** @brief The registered component a @c nodes generator looks for. */
        std::string component;
        /** @brief The action a @c smart_objects generator's slots offer; empty for any. */
        std::string action;
        /** @brief The tags a @c smart_objects generator's slots carry, comma-separated. */
        std::string tags;
        /** @brief Whether a @c grid's or @c rings' points move onto the navigation mesh. */
        bool project_to_navmesh{false};
    };

    /** @brief What a test measures (see the file notes). */
    enum class env_test_type : std::uint8_t
    {
        distance,
        path,
        direction,
        line_of_sight,
        overlap,
    };

    /** @brief The name of @p type in a file. */
    ALPHA_API std::string_view env_test_type_name(env_test_type type) noexcept;

    /** @brief The name of @p type in a file. */
    ALPHA_API std::string_view env_generator_type_name(env_generator_type type) noexcept;

    /** @brief Whether a test of @p type answers 1 or 0 (a boolean filter) rather than a measure. */
    inline bool is_boolean_test(env_test_type type) noexcept
    {
        return type == env_test_type::line_of_sight || type == env_test_type::overlap;
    }

    /** @brief How a scoring test maps its values to 0..1. */
    enum class env_normalization : std::uint8_t
    {
        /** @brief The lowest value standing to 0, the highest to 1. */
        range,
        /** @brief @ref env_score::min to 0, @ref env_score::max to 1, clamped. */
        fixed,
    };

    /** @brief How a test scores the candidates. */
    struct env_score
    {
        float weight{1.0f};
        /** @brief Whether a low value scores high. */
        bool prefer_low{false};
        env_normalization normalization{env_normalization::range};
        float min{0.0f};
        float max{1.0f};
    };

    /** @brief How a test filters the candidates. */
    struct env_filter
    {
        /** @brief The lowest value kept, for a measure. */
        std::optional<float> min;
        /** @brief The highest value kept, for a measure. */
        std::optional<float> max;
        /** @brief The value kept, for a boolean test. */
        bool expect{true};
    };

    /** @brief One test of a query. */
    struct env_test
    {
        env_test_type type{env_test_type::distance};
        /** @brief The context it measures from (@c to for a distance). */
        std::string context{env_query_querier};
        /** @brief A @c direction's reference context; empty for the forward axis of @ref context. */
        std::string toward;
        /** @brief A @c line_of_sight's eye height, or an @c overlap's sphere height, above its point. */
        float height{1.6f};
        /** @brief A @c line_of_sight's aim height above the candidate. */
        float target_height{1.0f};
        /** @brief An @c overlap's sphere radius, or a @c path's tolerance. */
        float radius{0.5f};
        std::optional<env_filter> filter;
        std::optional<env_score> score;
    };

    /** @brief An environment query: its generator, its tests and what it answers. */
    struct env_query
    {
        env_generator generator;
        std::vector<env_test> tests;
        /** @brief Whether it answers every candidate standing, sorted, or the best alone. */
        bool sorted{false};
        /** @brief The most candidates a sorted query answers; 0 for all. */
        std::size_t max_results{0};
    };

    /**
     * @brief Reads an environment query file's text (see the file notes);
     *        @c std::nullopt with @p error set when non-null on an error.
     *        @p label names the file in the warnings logged.
     */
    ALPHA_API std::optional<env_query>
    parse_env_query(std::string_view text, std::string_view label, std::string* error = nullptr);
} // namespace assets
