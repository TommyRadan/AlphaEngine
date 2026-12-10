// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <assets/state_tree.hpp>
#include <assets/utility.hpp>
#include <assets/utility_asset.hpp>
#include <core/math/dvec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/state_tree.hpp>
#include <runtime/ai/utility.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

// Utility scoring: the response curves, an option's score against one
// computed by hand, the choice's hysteresis and cooldown, and the
// behaviour tree's utility selector and the state tree's utility selection
// ticked by hand over a scene no engine made. Their leaves are the
// registered "ut_probe" task, which records "start <name>" and "stop <name>"
// and runs until stopped.

namespace
{
    namespace ai = runtime::ai;

    std::vector<std::string>& journal()
    {
        static std::vector<std::string> lines;
        return lines;
    }

    struct probe_task final : ai::task
    {
        std::string name;

        explicit probe_task(std::string task_name) : name{std::move(task_name)} {}

        ai::status start(ai::task_context&) override
        {
            journal().push_back("start " + name);
            return ai::status::running;
        }

        ai::status update(ai::task_context&) override
        {
            return ai::status::running;
        }

        void stop(ai::task_context&) override
        {
            journal().push_back("stop " + name);
        }
    };

    struct utility_fixture
    {
        utility_fixture()
        {
            journal().clear();
            ai::register_task("ut_probe",
                              [](const assets::behavior_tree_node& leaf) -> std::unique_ptr<ai::task>
                              {
                                  const auto it = leaf.args.find("name");
                                  const std::string* name =
                                      it != leaf.args.end() ? std::get_if<std::string>(&it->second) : nullptr;
                                  return std::make_unique<probe_task>(name != nullptr ? *name : std::string{});
                              });
            scenes.init();
            owner = &scenes.persistent_scene().create_node(core::string_id{"villager"});
        }

        ~utility_fixture()
        {
            scenes.quit();
            ai::unregister_task("ut_probe");
        }

        utility_fixture(const utility_fixture&) = delete;
        utility_fixture& operator=(const utility_fixture&) = delete;

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::node* owner{nullptr};
    };

    assets::utility_consideration
    consideration(assets::utility_input input, std::string key, float low, float high, bool invert = false)
    {
        assets::utility_consideration made;
        made.input = input;
        made.key = std::move(key);
        made.range_min = low;
        made.range_max = high;
        made.invert = invert;
        return made;
    }

    // A probe task leaf named @p name, scored by the blackboard number under @p key over [0, 1].
    std::string option(const std::string& name, const std::string& key)
    {
        return R"({"type": "task", "task": "ut_probe", "name": ")" + name + R"(", "args": {"name": ")" + name +
               R"("}, "utility": {"considerations": [{"input": "blackboard", "key": ")" + key + R"("}]}})";
    }

    std::shared_ptr<const assets::behavior_tree> parse_tree(const std::string& root)
    {
        std::string error;
        std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
            R"({"format": "alphaengine.behavior_tree", "version": 1, "root": )" + root + "}", "test", &error);
        REQUIRE_MESSAGE(tree.has_value(), error);
        return std::make_shared<const assets::behavior_tree>(std::move(*tree));
    }

    std::shared_ptr<const assets::state_tree> parse_states(const std::string& root)
    {
        std::string error;
        std::optional<assets::state_tree> tree = assets::parse_state_tree(
            R"({"format": "alphaengine.state_tree", "version": 1, "root": )" + root + "}", "test", &error);
        REQUIRE_MESSAGE(tree.has_value(), error);
        return std::make_shared<const assets::state_tree>(std::move(*tree));
    }

    // A state named @p name running a probe task of its name, scored by the blackboard number under @p key.
    std::string state(const std::string& name, const std::string& key)
    {
        return R"({"name": ")" + name + R"(", "tasks": [{"task": "ut_probe", "args": {"name": ")" + name +
               R"("}}], "utility": {"considerations": [{"input": "blackboard", "key": ")" + key + R"("}]}})";
    }
} // namespace

TEST_CASE("utility: each response curve maps its inputs to the expected values")
{
    assets::utility_curve linear;
    CHECK(assets::evaluate_utility_curve(linear, 0.25f) == doctest::Approx(0.25f));
    CHECK(assets::evaluate_utility_curve(linear, -1.0f) == doctest::Approx(0.0f));
    CHECK(assets::evaluate_utility_curve(linear, 2.0f) == doctest::Approx(1.0f));

    assets::utility_curve quad;
    quad.ease = core::math::easing::in_quad;
    CHECK(assets::evaluate_utility_curve(quad, 0.5f) == doctest::Approx(0.25f));
    quad.ease = core::math::easing::out_quad;
    CHECK(assets::evaluate_utility_curve(quad, 0.5f) == doctest::Approx(0.75f));

    // An easing that overshoots is clamped to [0, 1].
    assets::utility_curve back;
    back.ease = core::math::easing::in_back;
    CHECK(assets::evaluate_utility_curve(back, 0.1f) == doctest::Approx(0.0f));

    // A keyed curve blends linearly between its points and holds flat beyond them.
    assets::utility_curve keyed;
    for (const auto& [x, y] : std::array<std::pair<float, float>, 3>{{{0.2f, 0.0f}, {0.5f, 0.2f}, {1.0f, 1.0f}}})
    {
        core::math::keyframe<float> key;
        key.time = x;
        key.value = y;
        keyed.keyed.keys.push_back(key);
    }
    CHECK(assets::evaluate_utility_curve(keyed, 0.1f) == doctest::Approx(0.0f));
    CHECK(assets::evaluate_utility_curve(keyed, 0.35f) == doctest::Approx(0.1f));
    CHECK(assets::evaluate_utility_curve(keyed, 0.75f) == doctest::Approx(0.6f));

    // The input is normalised over its range, clamped, and inverted when asked.
    const assets::utility_consideration hunger = consideration(assets::utility_input::blackboard, "h", 0.0f, 100.0f);
    CHECK(assets::normalize_utility_input(hunger, 25.0) == doctest::Approx(0.25f));
    CHECK(assets::normalize_utility_input(hunger, 250.0) == doctest::Approx(1.0f));
    CHECK(assets::normalize_utility_input(hunger, -5.0) == doctest::Approx(0.0f));
    const assets::utility_consideration inverted =
        consideration(assets::utility_input::blackboard, "h", 0.0f, 100.0f, true);
    CHECK(assets::normalize_utility_input(inverted, 25.0) == doctest::Approx(0.75f));
    const assets::utility_consideration falling = consideration(assets::utility_input::blackboard, "h", 100.0f, 0.0f);
    CHECK(assets::normalize_utility_input(falling, 25.0) == doctest::Approx(0.75f));
    assets::utility_consideration curved = hunger;
    curved.curve.ease = core::math::easing::in_quad;
    CHECK(assets::respond(curved, 50.0) == doctest::Approx(0.25f));
}

TEST_CASE("utility: an option's score matches the one computed by hand")
{
    utility_fixture fixture;
    ai::blackboard board;
    board.set("hunger", 50.0);
    runtime::node& food = fixture.scenes.persistent_scene().create_node(core::string_id{"food"});
    food.set_world_position(core::math::dvec3{0.0, 30.0, 0.0});
    board.set("food", food.handle());
    ai::register_utility_input("threat", [](const ai::utility_context&) { return std::optional<double>{0.8}; });
    CHECK(ai::has_utility_input("threat"));

    assets::utility_option option;
    option.weight = 2.0f;
    option.considerations.push_back(consideration(assets::utility_input::blackboard, "hunger", 0.0f, 100.0f));
    option.considerations.push_back(consideration(assets::utility_input::distance, "food", 0.0f, 40.0f, true));
    option.considerations.push_back(consideration(assets::utility_input::function, "threat", 0.0f, 1.0f));

    const ai::utility_context context{*fixture.owner, board, nullptr};
    std::vector<float> answers;
    const float score = ai::score_option(option, context, &answers);
    REQUIRE(answers.size() == 3);
    CHECK(answers[0] == doctest::Approx(0.5f));
    CHECK(answers[1] == doctest::Approx(0.25f));
    CHECK(answers[2] == doctest::Approx(0.8f));
    // Three answers, each raised by (1 - a) * (1 - 1/3) * a, multiplied, times the weight.
    const double modification = 1.0 - 1.0 / 3.0;
    double expected = 1.0;
    for (const double a : {0.5, 0.25, 0.8})
    {
        expected *= a + (1.0 - a) * modification * a;
    }
    expected *= 2.0;
    CHECK(score == doctest::Approx(expected));
    CHECK(score == doctest::Approx(0.45333));

    // One answer is left as it is, and an option without considerations scores its weight.
    const std::array<float, 1> one{0.4f};
    CHECK(assets::combine_utility_scores(one, 1.0f) == doctest::Approx(0.4f));
    CHECK(assets::combine_utility_scores({}, 1.5f) == doctest::Approx(1.5f));

    // An input that cannot be read answers 0, and so scores the option 0.
    option.considerations.push_back(consideration(assets::utility_input::blackboard, "missing", 0.0f, 1.0f));
    CHECK(ai::score_option(option, context) == doctest::Approx(0.0f));
    CHECK(ai::score_consideration(consideration(assets::utility_input::perception, "seen", 0.0f, 1.0f), context) ==
          doctest::Approx(0.0f));
    CHECK(ai::unregister_utility_input("threat"));
    CHECK_FALSE(ai::has_utility_input("threat"));
    CHECK(ai::score_consideration(consideration(assets::utility_input::function, "threat", 0.0f, 1.0f), context) ==
          doctest::Approx(0.0f));
}

TEST_CASE("utility: the choice switches only once a rival leads by more than the hysteresis")
{
    ai::utility_selection selection;
    CHECK(selection.choose(std::array{0.6f, 0.5f}, 0.2f, 0.0f, 0.0) == 0);
    CHECK(selection.choose(std::array{0.5f, 0.65f}, 0.2f, 0.0f, 1.0) == 0);
    CHECK(selection.choose(std::array{0.5f, 0.7f}, 0.2f, 0.0f, 2.0) == 0);
    CHECK(selection.choose(std::array{0.5f, 0.71f}, 0.2f, 0.0f, 3.0) == 1);
    CHECK(selection.chosen_at() == doctest::Approx(3.0));
    // A chosen option that drops to 0 gives way at once.
    CHECK(selection.choose(std::array{0.3f, 0.0f}, 0.2f, 0.0f, 4.0) == 0);
    // Nothing above 0 chooses nothing.
    CHECK(selection.choose(std::array{0.0f, 0.0f}, 0.2f, 0.0f, 5.0) == ai::utility_selection::none);
    CHECK(selection.choose(std::array{0.0f, 0.1f}, 0.2f, 0.0f, 6.0) == 1);
}

TEST_CASE("utility: a cooldown holds the choice")
{
    ai::utility_selection selection;
    CHECK(selection.choose(std::array{0.6f, 0.5f}, 0.0f, 2.0f, 0.0) == 0);
    CHECK(selection.choose(std::array{0.1f, 0.9f}, 0.0f, 2.0f, 1.0) == 0);
    CHECK(selection.choose(std::array{0.1f, 0.9f}, 0.0f, 2.0f, 1.99) == 0);
    CHECK(selection.choose(std::array{0.1f, 0.9f}, 0.0f, 2.0f, 2.0) == 1);
    // The new choice is held from when it was made.
    CHECK(selection.choose(std::array{0.9f, 0.1f}, 0.0f, 2.0f, 3.0) == 1);
    CHECK(selection.choose(std::array{0.9f, 0.1f}, 0.0f, 2.0f, 4.0) == 0);
    selection.reset();
    CHECK(selection.chosen() == ai::utility_selection::none);
}

TEST_CASE("utility: a behaviour tree's utility selector runs its best child, held by hysteresis and cooldown")
{
    utility_fixture fixture;
    ai::tree_instance tree{
        parse_tree(R"({"type": "utility_selector", "hysteresis": 0.1, "cooldown": 1, "children": [)" +
                   option("eat", "hunger") + "," + option("sleep", "tired") + "]}")};
    tree.board().set("hunger", 0.8);
    tree.board().set("tired", 0.2);
    CHECK(tree.tick(*fixture.owner, nullptr, 0.5f) == ai::status::running);
    CHECK(journal() == std::vector<std::string>{"start eat"});
    CHECK(tree.node_states()[0].score < 0.0f);
    CHECK(tree.node_states()[1].score == doctest::Approx(0.8f));
    CHECK(tree.node_states()[2].score == doctest::Approx(0.2f));
    CHECK(tree.active_path() == std::vector<std::uint32_t>{0, 1});

    // Within the cooldown even a clear lead does not switch.
    tree.board().set("tired", 0.95);
    tree.tick(*fixture.owner, nullptr, 0.25f);
    CHECK(journal() == std::vector<std::string>{"start eat"});

    // Past the cooldown, a lead within the hysteresis does not switch either.
    tree.board().set("tired", 0.85);
    tree.tick(*fixture.owner, nullptr, 1.0f);
    CHECK(journal() == std::vector<std::string>{"start eat"});
    CHECK(tree.node_states()[2].score == doctest::Approx(0.85f));

    // A lead beyond it does: the running child is stopped and the rival started.
    tree.board().set("tired", 0.95);
    tree.tick(*fixture.owner, nullptr, 0.25f);
    CHECK(journal() == std::vector<std::string>{"start eat", "stop eat", "start sleep"});
    CHECK(tree.active_path() == std::vector<std::uint32_t>{0, 2});

    // Nothing scoring above 0 fails, stopping the running child.
    tree.board().set("hunger", 0.0);
    tree.board().set("tired", 0.0);
    CHECK(tree.tick(*fixture.owner, nullptr, 2.0f) == ai::status::failure);
    CHECK(journal().back() == "stop sleep");
    CHECK(tree.active_path().empty());
}

TEST_CASE("utility: a state tree state that selects by utility moves to the child it chooses")
{
    utility_fixture fixture;
    ai::state_tree_instance tree{parse_states(R"({"name": "day", "selection": "utility", "hysteresis": 0.1, )"
                                              R"("cooldown": 1, "children": [)" +
                                              state("eat", "hunger") + "," + state("sleep", "tired") + "," +
                                              state("work", "duty") + "]}")};
    tree.board().set("hunger", 0.3);
    tree.board().set("tired", 0.2);
    tree.board().set("duty", 0.6);
    tree.tick(*fixture.owner, nullptr, 0.5f);
    CHECK(tree.active_state() == "work");
    CHECK(journal() == std::vector<std::string>{"start work"});
    CHECK(tree.state_scores()[0] < 0.0f);
    CHECK(tree.state_scores()[1] == doctest::Approx(0.3f));
    CHECK(tree.state_scores()[3] == doctest::Approx(0.6f));

    // Within the cooldown it stays; past it a lead within the hysteresis keeps it too.
    tree.board().set("hunger", 0.9);
    tree.tick(*fixture.owner, nullptr, 0.25f);
    CHECK(tree.active_state() == "work");
    tree.board().set("hunger", 0.65);
    tree.tick(*fixture.owner, nullptr, 1.0f);
    CHECK(tree.active_state() == "work");

    // A clear lead moves to the rival, exiting the old state.
    tree.board().set("hunger", 0.9);
    tree.tick(*fixture.owner, nullptr, 0.25f);
    CHECK(tree.active_state() == "eat");
    CHECK(journal() == std::vector<std::string>{"start work", "stop work", "start eat"});

    // With nothing scoring above 0 the active child stays.
    tree.board().set("hunger", 0.0);
    tree.board().set("duty", 0.0);
    tree.board().set("tired", 0.0);
    tree.tick(*fixture.owner, nullptr, 2.0f);
    CHECK(tree.active_state() == "eat");
}

TEST_CASE("utility: a file's utility objects are read, and a wrong one is an error")
{
    const std::shared_ptr<const assets::behavior_tree> tree = parse_tree(R"({"type": "utility_selector", "children": [
        {"type": "wait", "seconds": 1, "utility": {"weight": 2, "considerations": [
            {"name": "hunger", "input": "blackboard", "key": "hunger", "range": [0, 100], "curve": "in_quad"},
            {"input": "distance", "key": "food", "range": [40, 0], "invert": true, "curve": [[0, 0], [1, 1]]},
            {"input": "perception", "key": "seen"},
            {"input": "function", "key": "threat"}]}}]})");
    REQUIRE(tree->nodes.size() == 2);
    CHECK(tree->nodes[0].type == assets::behavior_node_type::utility_selector);
    CHECK(assets::is_composite(assets::behavior_node_type::utility_selector));
    CHECK(assets::behavior_node_type_name(assets::behavior_node_type::utility_selector) == "utility_selector");
    const assets::utility_option& utility = tree->nodes[1].utility;
    CHECK(utility.present);
    CHECK(utility.weight == doctest::Approx(2.0f));
    REQUIRE(utility.considerations.size() == 4);
    CHECK(utility.considerations[0].name == "hunger");
    CHECK(utility.considerations[0].range_max == doctest::Approx(100.0f));
    CHECK(utility.considerations[0].curve.ease == core::math::easing::in_quad);
    CHECK(utility.considerations[1].range_min == doctest::Approx(40.0f));
    CHECK(utility.considerations[1].invert);
    CHECK(utility.considerations[1].curve.keyed.keys.size() == 2);
    CHECK(utility.considerations[2].input == assets::utility_input::perception);
    CHECK(utility.considerations[3].input == assets::utility_input::function);

    const auto fails = [](const std::string& utility_json)
    {
        std::string error;
        const std::optional<assets::behavior_tree> parsed = assets::parse_behavior_tree(
            R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "utility_selector", )"
            R"("children": [{"type": "wait", "seconds": 1, "utility": )" +
                utility_json + "}]}}",
            "test",
            &error);
        CHECK_FALSE(error.empty());
        return !parsed.has_value();
    };
    CHECK(fails(R"({"considerations": [{"input": "smell", "key": "x"}]})"));
    CHECK(fails(R"({"considerations": [{"input": "blackboard"}]})"));
    CHECK(fails(R"({"considerations": [{"input": "blackboard", "key": "x", "curve": "wobbly"}]})"));
    CHECK(fails(R"({"considerations": [{"input": "blackboard", "key": "x", "curve": [[0.5, 0], [0.2, 1]]}]})"));
    CHECK(fails(R"({"considerations": [{"input": "blackboard", "key": "x", "range": [1, 1]}]})"));
    CHECK(fails(R"({"weight": -1})"));

    std::string error;
    CHECK_FALSE(assets::parse_state_tree(
                    R"({"format": "alphaengine.state_tree", "version": 1, "root": {"name": "a", "selection": "best"}})",
                    "test",
                    &error)
                    .has_value());
    CHECK_FALSE(error.empty());
    const std::shared_ptr<const assets::state_tree> states =
        parse_states(R"({"name": "a", "selection": "utility", "hysteresis": 0.2, "cooldown": 3, "children": [)" +
                     state("b", "x") + "]}");
    CHECK(states->states[0].utility_selection);
    CHECK(states->states[0].hysteresis == doctest::Approx(0.2f));
    CHECK(states->states[0].cooldown == doctest::Approx(3.0f));
    CHECK(states->states[1].utility.considerations.size() == 1);
}

TEST_CASE("utility: a utility asset runs as a behaviour tree choosing among its options' actions")
{
    utility_fixture fixture;
    const std::string text = R"({"format": "alphaengine.utility", "version": 1,
        "blackboard": {"hunger": 0.7, "tired": 0.2}, "hysteresis": 0.05, "cooldown": 0.5,
        "options": [
            {"name": "eat", "action": {"task": "ut_probe", "args": {"name": "eat"}},
             "considerations": [{"input": "blackboard", "key": "hunger"}]},
            {"name": "sleep", "action": {"task": "ut_probe", "args": {"name": "sleep"}}, "weight": 1.5,
             "considerations": [{"input": "blackboard", "key": "tired"}]}]})";
    std::string error;
    std::optional<assets::behavior_tree> tree = assets::parse_utility_asset(text, "test", &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    REQUIRE(tree->nodes.size() == 3);
    CHECK(tree->nodes[0].type == assets::behavior_node_type::utility_selector);
    CHECK(tree->nodes[0].hysteresis == doctest::Approx(0.05f));
    CHECK(tree->nodes[0].seconds == doctest::Approx(0.5f));
    CHECK(tree->nodes[1].name == "eat");
    CHECK(tree->nodes[1].type == assets::behavior_node_type::task);
    CHECK(tree->nodes[2].utility.weight == doctest::Approx(1.5f));

    // Loaded by its path, it reads as the same tree.
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("villager.utility.json", text);
    CHECK(assets::is_utility_asset_path(file.generic_string()));
    const std::shared_ptr<const assets::behavior_tree> loaded =
        ai::load_behavior_tree(file.generic_string(), nullptr, &error);
    REQUIRE_MESSAGE(loaded != nullptr, error);
    CHECK(loaded->nodes.size() == 3);

    ai::tree_instance instance{loaded};
    instance.tick(*fixture.owner, nullptr, 0.25f);
    CHECK(journal() == std::vector<std::string>{"start eat"});
    instance.board().set("tired", 0.6);
    instance.tick(*fixture.owner, nullptr, 0.5f);
    CHECK(journal() == std::vector<std::string>{"start eat", "stop eat", "start sleep"});
    CHECK(instance.node_states()[2].score == doctest::Approx(0.9f));

    const auto fails = [](const std::string& options)
    {
        std::string problem;
        const bool read =
            assets::parse_utility_asset(
                R"({"format": "alphaengine.utility", "version": 1, "options": )" + options + "}", "test", &problem)
                .has_value();
        CHECK_FALSE(problem.empty());
        return !read;
    };
    CHECK(fails("[]"));
    CHECK(fails(R"([{"action": {"task": "log"}}])"));
    CHECK(fails(R"([{"name": "a"}])"));
    CHECK(fails(R"([{"name": "a", "action": {"task": "log"}}, {"name": "a", "action": {"task": "log"}}])"));
    CHECK(fails(R"([{"name": "a", "action": {"type": "wait", "task": "log"}}])"));
    CHECK(fails(R"([{"name": "a", "action": {"task": "log"}, "weight": "heavy"}])"));
}
