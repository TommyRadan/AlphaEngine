// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/state_tree.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/state_tree.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// State trees ticked by hand over a scene no engine made. Their tasks are
// the registered "st_probe" task, which records "enter <name>" as it starts
// and "exit <name>" as it is stopped, and answers what the blackboard key
// "<name>_answer" holds ("running" when it holds nothing); their conditions
// the registered "st_flag", which holds while the blackboard's boolean
// under its "key" is true.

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

        static ai::status answer(ai::task_context& context, const std::string& name)
        {
            const std::string said = context.board.get_string(name + "_answer", "running");
            return said == "success"   ? ai::status::success
                   : said == "failure" ? ai::status::failure
                                       : ai::status::running;
        }

        ai::status start(ai::task_context& context) override
        {
            CHECK(context.state_tree != nullptr);
            CHECK(context.tree == nullptr);
            journal().push_back("enter " + name);
            return answer(context, name);
        }

        ai::status update(ai::task_context& context) override
        {
            return answer(context, name);
        }

        void stop(ai::task_context&) override
        {
            journal().push_back("exit " + name);
        }
    };

    struct state_tree_fixture
    {
        state_tree_fixture()
        {
            journal().clear();
            ai::register_task("st_probe",
                              [](const assets::behavior_tree_node& leaf) -> std::unique_ptr<ai::task>
                              {
                                  const auto it = leaf.args.find("name");
                                  const std::string* name =
                                      it != leaf.args.end() ? std::get_if<std::string>(&it->second) : nullptr;
                                  return std::make_unique<probe_task>(name != nullptr ? *name : std::string{});
                              });
            ai::register_condition(
                "st_flag", [](ai::task_context& context) { return context.board.get_bool(context.arg_string("key")); });
            scenes.init();
            owner = &scenes.persistent_scene().create_node(core::string_id{"sentry"});
        }

        ~state_tree_fixture()
        {
            instance.reset();
            scenes.quit();
            ai::unregister_task("st_probe");
            ai::unregister_condition("st_flag");
        }

        state_tree_fixture(const state_tree_fixture&) = delete;
        state_tree_fixture& operator=(const state_tree_fixture&) = delete;

        static std::shared_ptr<const assets::state_tree> parse(const std::string& root, const std::string& rest = "")
        {
            std::string error;
            std::optional<assets::state_tree> tree = assets::parse_state_tree(
                R"({"format": "alphaengine.state_tree", "version": 1, "root": )" + root + rest + "}", "test", &error);
            REQUIRE_MESSAGE(tree.has_value(), error);
            return std::make_shared<const assets::state_tree>(std::move(*tree));
        }

        void load(const std::string& root, const std::string& rest = "")
        {
            instance = std::make_unique<ai::state_tree_instance>(parse(root, rest));
        }

        void tick(float delta = 0.25f)
        {
            instance->tick(*owner, nullptr, delta);
        }

        ai::blackboard& board()
        {
            return instance->board();
        }

        std::string state() const
        {
            return std::string{instance->active_state()};
        }

        std::vector<std::string> path() const
        {
            std::vector<std::string> names;
            for (const std::uint32_t index : instance->active_path())
            {
                names.push_back(instance->tree().states[index].name);
            }
            return names;
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::node* owner{nullptr};
        std::unique_ptr<ai::state_tree_instance> instance;
    };

    std::string probe(const std::string& name)
    {
        return R"({"task": "st_probe", "args": {"name": ")" + name + R"("}})";
    }

    std::string flag(const std::string& key)
    {
        return R"({"condition": "st_flag", "args": {"key": ")" + key + R"("}})";
    }
} // namespace

TEST_CASE("state tree: selection picks the first child whose conditions hold, down to a leaf state")
{
    state_tree_fixture fixture;
    fixture.load(R"({"name": "root", "children": [
        {"name": "attack", "conditions": [)" +
                 flag("sees") + R"(], "children": [
            {"name": "shoot", "conditions": [)" +
                 flag("armed") + R"(]},
            {"name": "charge"}]},
        {"name": "alert", "conditions": [)" +
                 flag("heard") + R"(]},
        {"name": "idle"}]})");
    CHECK(fixture.path().empty());
    fixture.tick();
    CHECK(fixture.path() == std::vector<std::string>{"root", "idle"});
    CHECK(fixture.state() == "idle");

    // Selection runs again only from the root of a fresh start.
    fixture.board().set("sees", true);
    fixture.instance->stop(*fixture.owner, nullptr);
    fixture.tick();
    CHECK(fixture.path() == std::vector<std::string>{"root", "attack", "charge"});
    fixture.board().set("armed", true);
    fixture.instance->stop(*fixture.owner, nullptr);
    fixture.tick();
    CHECK(fixture.path() == std::vector<std::string>{"root", "attack", "shoot"});
    CHECK(fixture.instance->is_active("attack"));
    CHECK_FALSE(fixture.instance->is_active("idle"));

    // A root whose conditions fail selects nothing, and tries again on the next tick.
    fixture.load(R"({"name": "root", "conditions": [)" + flag("awake") + R"(], "children": [{"name": "idle"}]})");
    fixture.tick();
    CHECK(fixture.path().empty());
    CHECK(fixture.state().empty());
    fixture.board().set("awake", true);
    fixture.tick();
    CHECK(fixture.state() == "idle");
}

TEST_CASE("state tree: every kind of transition fires")
{
    state_tree_fixture fixture;
    fixture.load(R"({"name": "root", "children": [
        {"name": "work", "tasks": [)" +
                 probe("work") + R"(], "transitions": [
            {"on": "success", "to": "done"}, {"on": "failure", "to": "failed"}]},
        {"name": "done", "transitions": [{"on": "event", "event": "again", "to": "waiting"}]},
        {"name": "failed", "transitions": [{"on": "condition", "condition": )" +
                 flag("retry") + R"(, "to": "waiting"}]},
        {"name": "waiting", "transitions": [{"on": "delay", "seconds": 1, "to": "work"}]}]})");
    fixture.tick();
    CHECK(fixture.state() == "work");
    fixture.tick();
    CHECK(fixture.state() == "work");

    // Success.
    fixture.board().set("work_answer", std::string{"success"});
    fixture.tick();
    CHECK(fixture.state() == "done");
    CHECK(fixture.instance->transitions() == 1);

    // An event, seen by the next tick and then forgotten.
    fixture.tick();
    CHECK(fixture.state() == "done");
    fixture.instance->send_event("other");
    fixture.tick();
    CHECK(fixture.state() == "done");
    fixture.instance->send_event("again");
    fixture.tick();
    CHECK(fixture.state() == "waiting");

    // A delay of a second, at a quarter of a second a tick.
    fixture.board().set("work_answer", std::string{"failure"});
    fixture.tick();
    fixture.tick();
    fixture.tick();
    CHECK(fixture.state() == "waiting");
    CHECK(fixture.instance->state_seconds() == doctest::Approx(0.75));
    fixture.tick();
    CHECK(fixture.state() == "work");

    // Failure: the task failed as it started.
    fixture.tick();
    CHECK(fixture.state() == "failed");

    // A condition, checked on every tick.
    fixture.tick();
    CHECK(fixture.state() == "failed");
    fixture.board().set("retry", true);
    fixture.tick();
    CHECK(fixture.state() == "waiting");
}

TEST_CASE("state tree: exit and enter hooks run in order, leaf first out and root first in")
{
    state_tree_fixture fixture;
    fixture.load(R"({"name": "root", "tasks": [)" + probe("root") + R"(], "children": [
        {"name": "a", "tasks": [)" +
                 probe("a") +
                 R"(], "children": [
            {"name": "a1", "tasks": [)" +
                 probe("a1") + R"(], "transitions": [
                {"on": "event", "event": "switch", "to": "b"},
                {"on": "event", "event": "redo", "to": "a"}]}]},
        {"name": "b", "tasks": [)" +
                 probe("b") + R"(], "children": [{"name": "b1", "tasks": [)" + probe("b1") + R"(]}]}]})");
    fixture.tick();
    CHECK(journal() == std::vector<std::string>{"enter root", "enter a", "enter a1"});

    journal().clear();
    fixture.instance->send_event("redo");
    fixture.tick();
    // A transition to an active state exits it and its descendants and enters them again.
    CHECK(journal() == std::vector<std::string>{"exit a1", "exit a", "enter a", "enter a1"});

    journal().clear();
    fixture.instance->send_event("switch");
    fixture.tick();
    CHECK(journal() == std::vector<std::string>{"exit a1", "exit a", "enter b", "enter b1"});
    CHECK(fixture.path() == std::vector<std::string>{"root", "b", "b1"});

    journal().clear();
    fixture.instance->stop(*fixture.owner, nullptr);
    CHECK(journal() == std::vector<std::string>{"exit b1", "exit b", "exit root"});
    CHECK(fixture.path().empty());
}

TEST_CASE("state tree: a parent's transition takes over from its leaf's, and an untakeable one is skipped")
{
    state_tree_fixture fixture;
    fixture.load(R"({"name": "root", "transitions": [{"on": "event", "event": "panic", "to": "flee"}], "children": [
        {"name": "patrol", "transitions": [{"on": "event", "event": "panic", "to": "guarded"}]},
        {"name": "guarded", "conditions": [)" +
                 flag("never") + R"(]},
        {"name": "flee"}]})");
    fixture.tick();
    CHECK(fixture.state() == "patrol");
    fixture.instance->send_event("panic");
    fixture.tick();
    // The leaf's transition goes to a state whose condition fails; the root's is taken.
    CHECK(fixture.state() == "flee");
}

TEST_CASE("state tree: evaluators fill the blackboard before the states' conditions read it")
{
    state_tree_fixture fixture;
    fixture.load(R"({"name": "root", "children": [
        {"name": "armed", "conditions": [)" +
                     flag("loaded") + R"(]},
        {"name": "empty"}]})",
                 R"(, "evaluators": [{"task": "set", "args": {"key": "loaded", "value": true}}])");
    fixture.tick();
    CHECK(fixture.state() == "armed");
}

TEST_CASE("state tree: the component ticks its tree, hands it events and exits its states when disabled")
{
    state_tree_fixture fixture;
    auto* component = fixture.owner->add_component(runtime::state_tree_component{state_tree_fixture::parse(
        R"({"name": "root", "children": [
            {"name": "idle", "tasks": [)" +
        probe("idle") + R"(], "transitions": [{"on": "event", "event": "alarm", "to": "alert"}]},
            {"name": "alert"}]})")});
    REQUIRE(component != nullptr);
    runtime::tick_state_trees(fixture.scenes, 0.25f);
    REQUIRE(component->instance() != nullptr);
    CHECK(component->instance()->active_state() == "idle");
    component->send_event("alarm");
    runtime::tick_state_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->active_state() == "alert");

    component->set_tree(state_tree_fixture::parse(R"({"name": "root", "tasks": [)" + probe("solo") + "]}"));
    runtime::tick_state_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->active_state() == "root");
    journal().clear();
    component->set_enabled(false);
    CHECK(journal() == std::vector<std::string>{"exit solo"});
    runtime::tick_state_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->active_state().empty());
}
