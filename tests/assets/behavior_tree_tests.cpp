// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <utility>
#include <variant>

#include <assets/behavior_tree.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string refusal(const std::string& text)
    {
        std::string error;
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(assets::parse_behavior_tree(text, "test.btree.json", &error).has_value());
        return error;
    }

    // A file around @p root.
    std::string file_of(const std::string& root, const std::string& blackboard = "{}")
    {
        return R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": )" + blackboard +
               R"(, "root": )" + root + "}";
    }
} // namespace

TEST_CASE("behavior tree asset: every node type reads, the root first and each node's children after it")
{
    const std::string text = file_of(R"({
        "type": "selector", "name": "root", "children": [
            {"type": "reactive_sequence", "name": "chase", "children": [
                {"type": "condition", "condition": "is_set", "args": {"key": "target"}},
                {"type": "timeout", "seconds": 5, "child":
                    {"type": "task", "task": "move_to", "args": {"key": "target", "speed": 3.5}}}
            ]},
            {"type": "sequence", "children": [
                {"type": "cooldown", "seconds": 2, "child": {"type": "task", "script": "scripts/ai/look.lua"}},
                {"type": "repeat", "count": 3, "child": {"type": "wait", "seconds": 0.5}},
                {"type": "inverter", "child": {"type": "condition", "script": "scripts/ai/alert.lua"}},
                {"type": "succeeder", "child": {"type": "task", "task": "log", "args": {"message": "hi"}}},
                {"type": "parallel", "success": "one", "children": [
                    {"type": "wait", "seconds": 1}, {"type": "wait", "seconds": 2}
                ]}
            ]}
        ]})",
                                     R"({"alert": false, "count": 2, "mode": "patrol", "home": [1, 2, 3]})");
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(text, "test", &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    REQUIRE(tree->nodes.size() == 17);
    const assets::behavior_tree_node& root = tree->nodes[0];
    CHECK(root.type == assets::behavior_node_type::selector);
    CHECK(root.name == "root");
    REQUIRE(root.children.size() == 2);
    const assets::behavior_tree_node& chase = tree->nodes[root.children[0]];
    CHECK(chase.type == assets::behavior_node_type::reactive_sequence);
    const assets::behavior_tree_node& check = tree->nodes[chase.children[0]];
    CHECK(check.type == assets::behavior_node_type::condition);
    CHECK(check.leaf == "is_set");
    CHECK(std::get<std::string>(check.args.at("key")) == "target");
    const assets::behavior_tree_node& timeout = tree->nodes[chase.children[1]];
    CHECK(timeout.seconds == doctest::Approx(5.0f));
    const assets::behavior_tree_node& move = tree->nodes[timeout.children[0]];
    CHECK(move.leaf == "move_to");
    CHECK(std::get<double>(move.args.at("speed")) == doctest::Approx(3.5));
    const assets::behavior_tree_node& patrol = tree->nodes[root.children[1]];
    REQUIRE(patrol.children.size() == 5);
    CHECK(tree->nodes[tree->nodes[patrol.children[0]].children[0]].script == "scripts/ai/look.lua");
    CHECK(tree->nodes[patrol.children[1]].count == 3);
    CHECK_FALSE(tree->nodes[patrol.children[4]].parallel_all);
    for (std::size_t i = 0; i < tree->nodes.size(); ++i)
    {
        for (const std::uint32_t child : tree->nodes[i].children)
        {
            CHECK(child > i);
        }
    }
    CHECK(std::get<bool>(tree->blackboard.at("alert")) == false);
    CHECK(std::get<double>(tree->blackboard.at("count")) == doctest::Approx(2.0));
    CHECK(std::get<std::string>(tree->blackboard.at("mode")) == "patrol");
    const core::math::vec3 home = std::get<core::math::vec3>(tree->blackboard.at("home"));
    CHECK(home.z == doctest::Approx(3.0f));
    CHECK(assets::behavior_node_type_name(assets::behavior_node_type::reactive_sequence) == "reactive_sequence");
}

TEST_CASE("behavior tree asset: a file that is not a tree this build reads is refused with the reason")
{
    CHECK(refusal("[1, 2]") == "not a JSON object");
    CHECK(refusal(R"({"format": "something", "version": 1, "root": {}})").find("'format'") != std::string::npos);
    CHECK(refusal(R"({"format": "alphaengine.behavior_tree", "version": 9, "root": {}})").find("'version'") !=
          std::string::npos);
    CHECK(refusal(R"({"format": "alphaengine.behavior_tree", "version": 1})") == "it has no 'root'");
    CHECK(refusal(file_of(R"({"type": "dance"})")).find("'dance'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "sequence", "children": []})")).find("'children'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "inverter"})")).find("'child'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "wait"})")).find("'seconds'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "wait", "seconds": -1})")).find("'seconds'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "task"})")).find("one of 'task'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "task", "task": "a", "script": "b.lua"})")).find("one of") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "task", "task": "a", "args": {"bad": {"x": 1}}})")).find("'bad'") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"type": "repeat", "count": -2, "child": {"type": "wait", "seconds": 1}})"))
              .find("'count'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "parallel", "success": "some", "children": [{"type": "wait", "seconds": 1}]})"))
              .find("'success'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "wait", "seconds": 1})", R"({"key": [1, 2]})")).find("'key'") !=
          std::string::npos);
    // Beyond what a float holds.
    CHECK(refusal(file_of(R"({"type": "wait", "seconds": 1e300})")).find("'seconds'") != std::string::npos);
    CHECK(refusal(file_of(R"({"type": "wait", "seconds": 1})", R"({"key": [1e300, 0, 0]})")).find("'key'") !=
          std::string::npos);

    // Deeper than the limit.
    std::string deep = R"({"type": "wait", "seconds": 1})";
    for (int i = 0; i < assets::max_behavior_tree_depth; ++i)
    {
        std::string wrapped = R"({"type": "inverter", "child": )";
        wrapped.append(deep).append("}");
        deep = std::move(wrapped);
    }
    CHECK(refusal(file_of(deep)).find("deeper") != std::string::npos);
}

TEST_CASE("behavior tree asset: a key the format does not list is a warning, not an error")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    std::string error;
    CHECK(assets::parse_behavior_tree(file_of(R"({"type": "wait", "seconds": 1, "colour": "red"})"), "test", &error)
              .has_value());
}
