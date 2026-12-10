// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <variant>

#include <assets/state_tree.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string file_of(const std::string& root, const std::string& rest = "")
    {
        return R"({"format": "alphaengine.state_tree", "version": 1, "root": )" + root + rest + "}";
    }

    std::string refusal(const std::string& text)
    {
        std::string error;
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(assets::parse_state_tree(text, "test.statetree.json", &error).has_value());
        return error;
    }
} // namespace

TEST_CASE("state tree asset: states, their leaves and transitions, the evaluators and the blackboard read")
{
    std::string error;
    const std::optional<assets::state_tree> tree = assets::parse_state_tree(
        file_of(
            R"({"name": "sentry", "children": [
            {"name": "attack",
             "conditions": [{"condition": "is_set", "args": {"key": "target"}}],
             "tasks": [{"task": "set", "args": {"key": "mode", "value": "attack"}}, {"script": "scripts/aim.lua"}],
             "transitions": [{"on": "event", "event": "lost", "to": "alert"},
                             {"on": "failure", "to": "idle"}]},
            {"name": "alert",
             "transitions": [{"on": "delay", "seconds": 3, "to": "idle"},
                             {"on": "condition", "condition": {"condition": "is_set", "args": {"key": "target"}}, "to": "attack"}],
             "children": [{"name": "look", "transitions": [{"on": "success", "to": "sentry"}]}]},
            {"name": "idle"}]})",
            R"(, "blackboard": {"mode": "idle", "range": 12, "home": [1, 2, 3]}, "evaluators": [{"task": "log", "args": {"message": "tick"}}])"),
        "test.statetree.json",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    REQUIRE(tree->states.size() == 5);
    CHECK(tree->states[0].name == "sentry");
    CHECK(tree->states[0].parent == assets::no_state);
    CHECK(tree->states[0].children == std::vector<std::uint32_t>{1, 2, 4});
    CHECK(tree->find("look") == 3);
    CHECK(tree->states[3].parent == 2);
    CHECK(tree->find("nowhere") == assets::no_state);

    const assets::state_tree_state& attack = tree->states[1];
    REQUIRE(attack.conditions.size() == 1);
    CHECK(attack.conditions[0].type == assets::behavior_node_type::condition);
    CHECK(attack.conditions[0].leaf == "is_set");
    REQUIRE(attack.tasks.size() == 2);
    CHECK(attack.tasks[0].leaf == "set");
    CHECK(std::get<std::string>(attack.tasks[0].args.at("value")) == "attack");
    CHECK(attack.tasks[1].script == "scripts/aim.lua");
    REQUIRE(attack.transitions.size() == 2);
    CHECK(attack.transitions[0].trigger == assets::state_transition_trigger::event);
    CHECK(attack.transitions[0].event == "lost");
    CHECK(attack.transitions[0].target == 2);
    CHECK(attack.transitions[1].trigger == assets::state_transition_trigger::failure);
    CHECK(attack.transitions[1].target == 4);

    const assets::state_tree_state& alert = tree->states[2];
    CHECK(alert.transitions[0].trigger == assets::state_transition_trigger::delay);
    CHECK(alert.transitions[0].seconds == 3.0f);
    CHECK(alert.transitions[1].condition.leaf == "is_set");
    CHECK(alert.transitions[1].target == 1);
    CHECK(tree->states[3].transitions[0].target == 0);

    REQUIRE(tree->evaluators.size() == 1);
    CHECK(tree->evaluators[0].leaf == "log");
    CHECK(std::get<double>(tree->blackboard.at("range")) == 12.0);
    CHECK(std::get<core::math::vec3>(tree->blackboard.at("home")).z == 3.0f);
}

TEST_CASE("state tree asset: a malformed state tree is an error that says why")
{
    CHECK(refusal("[]") == "not a JSON object");
    CHECK(refusal(R"({"format": "alphaengine.state_tree", "version": 1})").find("root") != std::string::npos);
    CHECK(refusal(file_of(R"({"children": []})")).find("name") != std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "children": [{"name": "a"}]})")).find("another state") != std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "transitions": [{"on": "success", "to": "b"}]})")).find("'b'") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "transitions": [{"on": "success"}]})")).find("'to'") != std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "transitions": [{"on": "whenever", "to": "a"}]})")).find("whenever") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "transitions": [{"on": "event", "to": "a"}]})")).find("event") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "transitions": [{"on": "delay", "seconds": -1, "to": "a"}]})"))
              .find("seconds") != std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "transitions": [{"on": "condition", "to": "a"}]})")).find("condition") !=
          std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "tasks": [{"args": {}}]})")).find("'task'") != std::string::npos);
    CHECK(refusal(file_of(R"({"name": "a", "tasks": [{"task": "set", "args": {"value": [1, 2]}}]})"))
              .find("array of three") != std::string::npos);
}
