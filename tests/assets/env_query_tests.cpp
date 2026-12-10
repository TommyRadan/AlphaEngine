// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>

#include <assets/env_query.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string file_of(const std::string& generator, const std::string& tests = "[]", const std::string& rest = "")
    {
        return R"({"format": "alphaengine.env_query", "version": 1, "generator": )" + generator + R"(, "tests": )" +
               tests + rest + "}";
    }

    std::string refusal(const std::string& text)
    {
        std::string error;
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(assets::parse_env_query(text, "test.envquery.json", &error).has_value());
        return error;
    }
} // namespace

TEST_CASE("env query asset: a generator, its tests and the result read with their defaults")
{
    std::string error;
    const std::optional<assets::env_query> query = assets::parse_env_query(
        file_of(R"({"type": "navmesh", "around": "last_seen", "radius": 4, "count": 24, "seed": 7})",
                R"([{"type": "path", "score": {"weight": 2, "prefer": "low"}},
                    {"type": "line_of_sight", "from": "target", "filter": false},
                    {"type": "distance", "to": "last_seen", "filter": {"max": 3}},
                    {"type": "direction", "toward": "target", "score": {"normalize": "fixed", "min": -1, "max": 1}},
                    {"type": "overlap", "radius": 0.4, "filter": false}])",
                R"(, "result": "sorted", "max_results": 5)"),
        "test.envquery.json",
        &error);
    REQUIRE_MESSAGE(query.has_value(), error);
    CHECK(query->generator.type == assets::env_generator_type::navmesh);
    CHECK(query->generator.around == "last_seen");
    CHECK(query->generator.radius == 4.0f);
    CHECK(query->generator.count == 24);
    CHECK(query->generator.seed == 7u);
    REQUIRE(query->tests.size() == 5);

    const assets::env_test& path = query->tests[0];
    CHECK(path.type == assets::env_test_type::path);
    CHECK(path.context == "querier");
    CHECK(path.radius == 0.5f);
    CHECK_FALSE(path.filter.has_value());
    REQUIRE(path.score.has_value());
    CHECK(path.score->weight == 2.0f);
    CHECK(path.score->prefer_low);
    CHECK(path.score->normalization == assets::env_normalization::range);

    const assets::env_test& sight = query->tests[1];
    CHECK(sight.context == "target");
    CHECK(sight.height == 1.6f);
    CHECK(sight.target_height == 1.0f);
    REQUIRE(sight.filter.has_value());
    CHECK_FALSE(sight.filter->expect);

    const assets::env_test& distance = query->tests[2];
    REQUIRE(distance.filter.has_value());
    CHECK_FALSE(distance.filter->min.has_value());
    CHECK(distance.filter->max == 3.0f);

    const assets::env_test& direction = query->tests[3];
    CHECK(direction.toward == "target");
    REQUIRE(direction.score.has_value());
    CHECK(direction.score->normalization == assets::env_normalization::fixed);
    CHECK(direction.score->min == -1.0f);
    CHECK_FALSE(direction.score->prefer_low);

    const assets::env_test& overlap = query->tests[4];
    CHECK(overlap.radius == 0.4f);
    CHECK(overlap.height == 1.0f);

    CHECK(query->sorted);
    CHECK(query->max_results == 5);

    const std::optional<assets::env_query> plain =
        assets::parse_env_query(file_of(R"({"type": "grid"})"), "plain.envquery.json", &error);
    REQUIRE(plain.has_value());
    CHECK(plain->generator.around == "querier");
    CHECK(plain->generator.extent == 10.0f);
    CHECK(plain->generator.spacing == 2.0f);
    CHECK_FALSE(plain->sorted);
}

TEST_CASE("env query asset: a malformed query is an error that says why")
{
    CHECK(refusal("[]") == "not a JSON object");
    CHECK(refusal(R"({"format": "alphaengine.env_query", "version": 2, "generator": {"type": "grid"}})")
              .find("version") != std::string::npos);
    CHECK(refusal(R"({"format": "alphaengine.env_query", "version": 1})").find("generator") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "spiral"})")).find("spiral") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid", "spacing": 0})")).find("spacing") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid", "extent": 1000, "spacing": 1})")).find("candidates") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"type": "nodes"})")).find("component") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", R"([{"type": "distance"}])")).find("neither") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", R"([{"type": "smell", "score": {}}])")).find("smell") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", R"([{"type": "line_of_sight", "filter": {"max": 1}}])"))
              .find("boolean") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", R"([{"type": "distance", "filter": true}])")).find("min") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", R"([{"type": "distance", "score": {"prefer": "middle"}}])"))
              .find("prefer") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", R"([{"type": "distance", "score": {"normalize": "fixed"}}])"))
              .find("min") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "grid"})", "[]", R"(, "result": "worst")")).find("result") != std::string::npos);
}
