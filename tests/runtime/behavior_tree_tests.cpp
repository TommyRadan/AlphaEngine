// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/module_objects.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

// Trees ticked by hand over a scene no engine made, their leaves the
// registered "probe" task: it answers what the blackboard key
// "<name>_answer" holds ("running" when it holds nothing), and counts its
// starts, updates and stops by its "name" argument.

namespace
{
    namespace ai = runtime::ai;

    struct probe_counts
    {
        int starts{0};
        int updates{0};
        int stops{0};
    };

    std::map<std::string, probe_counts>& counts()
    {
        static std::map<std::string, probe_counts> all;
        return all;
    }

    ai::status answer_of(ai::task_context& context, const std::string& name)
    {
        const std::string answer = context.board.get_string(name + "_answer", "running");
        return answer == "success"   ? ai::status::success
               : answer == "failure" ? ai::status::failure
                                     : ai::status::running;
    }

    struct probe_task final : ai::task
    {
        std::string name;

        explicit probe_task(std::string task_name) : name{std::move(task_name)} {}

        ai::status start(ai::task_context& context) override
        {
            ++counts()[name].starts;
            return answer_of(context, name);
        }

        ai::status update(ai::task_context& context) override
        {
            ++counts()[name].updates;
            return answer_of(context, name);
        }

        void stop(ai::task_context&) override
        {
            ++counts()[name].stops;
        }
    };

    struct tree_fixture
    {
        tree_fixture()
        {
            counts().clear();
            ai::register_task("probe",
                              [](const assets::behavior_tree_node& leaf)
                              {
                                  const auto it = leaf.args.find("name");
                                  const std::string* name =
                                      it != leaf.args.end() ? std::get_if<std::string>(&it->second) : nullptr;
                                  return std::make_unique<probe_task>(name != nullptr ? *name : leaf.name);
                              });
            ai::register_condition(
                "flag", [](ai::task_context& context) { return context.board.get_bool(context.arg_string("key")); });
            scenes.init();
            owner = &scenes.persistent_scene().create_node(core::string_id{"agent"});
        }

        ~tree_fixture()
        {
            instance.reset();
            scenes.quit();
            ai::unregister_task("probe");
            ai::unregister_condition("flag");
        }

        tree_fixture(const tree_fixture&) = delete;
        tree_fixture& operator=(const tree_fixture&) = delete;

        void load(const std::string& root, const std::string& blackboard = "{}")
        {
            std::string error;
            const std::optional<assets::behavior_tree> tree =
                assets::parse_behavior_tree(R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": )" +
                                                blackboard + R"(, "root": )" + root + "}",
                                            "test",
                                            &error);
            REQUIRE_MESSAGE(tree.has_value(), error);
            instance = std::make_unique<ai::tree_instance>(std::make_shared<const assets::behavior_tree>(*tree));
        }

        ai::status tick(float delta = 0.25f)
        {
            return instance->tick(*owner, nullptr, delta);
        }

        ai::blackboard& board()
        {
            return instance->board();
        }

        std::vector<std::string> path() const
        {
            std::vector<std::string> names;
            for (const std::uint32_t index : instance->active_path())
            {
                names.push_back(instance->tree().nodes[index].name);
            }
            return names;
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::node* owner{nullptr};
        std::unique_ptr<ai::tree_instance> instance;
    };

    std::string probe(const std::string& name)
    {
        return R"({"type": "task", "task": "probe", "name": ")" + name + R"(", "args": {"name": ")" + name + R"("}})";
    }

    // Patrol, unless the blackboard's "target" is set: then chase it.
    const std::string k_guard = R"({"type": "selector", "name": "root", "children": [
        {"type": "reactive_sequence", "name": "chase", "children": [
            {"type": "condition", "condition": "is_set", "name": "sees", "args": {"key": "target"}},
            )" + probe("chase") +
                                R"(
        ]},
        {"type": "sequence", "name": "patrol", "children": [
            {"type": "task", "task": "set", "name": "next", "args": {"key": "waypoint", "value": "b"}},
            )" + probe("walk") + R"(
        ]}
    ]})";
} // namespace

TEST_CASE("behavior tree: a guard patrols, chases while its target is set, stopping the patrol, then patrols again")
{
    tree_fixture fixture;
    fixture.load(k_guard);

    CHECK(fixture.tick() == ai::status::running);
    CHECK(fixture.board().get_string("waypoint") == "b");
    CHECK(fixture.path() == std::vector<std::string>{"root", "patrol", "walk"});
    CHECK(counts()["walk"].starts == 1);
    fixture.tick();
    CHECK(counts()["walk"].updates == 1);

    // A target: the chase branch outranks the patrol, which is stopped.
    fixture.board().set("target", core::math::vec3{4.0f, 0.0f, 0.0f});
    CHECK(fixture.tick() == ai::status::running);
    CHECK(fixture.path() == std::vector<std::string>{"root", "chase", "chase"});
    CHECK(counts()["walk"].stops == 1);
    CHECK(counts()["chase"].starts == 1);
    fixture.tick();
    CHECK(counts()["chase"].updates == 1);

    // The target lost: the reactive sequence's condition fails, the chase
    // stops, and the patrol starts over from its first child.
    fixture.board().erase("target");
    fixture.board().erase("waypoint");
    CHECK(fixture.tick() == ai::status::running);
    CHECK(counts()["chase"].stops == 1);
    CHECK(counts()["walk"].starts == 2);
    CHECK(fixture.board().get_string("waypoint") == "b");
    CHECK(fixture.path() == std::vector<std::string>{"root", "patrol", "walk"});

    // The live state a tool reads.
    const std::span<const ai::node_state> states = fixture.instance->node_states();
    CHECK(states[0].running);
    CHECK(states[0].last_tick == fixture.instance->ticks());
    CHECK(fixture.instance->last_status() == ai::status::running);
}

TEST_CASE("behavior tree: a sequence resumes at its running child and a finished tree starts again from the root")
{
    tree_fixture fixture;
    fixture.load(R"({"type": "sequence", "name": "steps", "children": [)" + probe("one") + "," + probe("two") + "]}");
    fixture.board().set("one_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::running);
    CHECK(counts()["one"].starts == 1);
    CHECK(counts()["two"].starts == 1);
    fixture.board().set("one_answer", std::string{"failure"});
    fixture.tick();
    // The first child is not run again while the second runs.
    CHECK(counts()["one"].starts == 1);
    CHECK(counts()["two"].updates == 1);
    fixture.board().set("two_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::success);
    // Next tick starts from the root: the first child fails now.
    CHECK(fixture.tick() == ai::status::failure);
    CHECK(counts()["one"].starts == 2);
    CHECK(counts()["two"].stops == 0);
}

TEST_CASE("behavior tree: the decorators invert, succeed, repeat, cool down and time out")
{
    tree_fixture fixture;
    fixture.load(R"({"type": "inverter", "child": )" + probe("a") + "}");
    fixture.board().set("a_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::failure);
    fixture.board().set("a_answer", std::string{"failure"});
    CHECK(fixture.tick() == ai::status::success);

    fixture.load(R"({"type": "succeeder", "child": )" + probe("b") + "}");
    fixture.board().set("b_answer", std::string{"failure"});
    CHECK(fixture.tick() == ai::status::success);

    fixture.load(R"({"type": "repeat", "count": 3, "child": )" + probe("c") + "}");
    fixture.board().set("c_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::running);
    CHECK(fixture.tick() == ai::status::running);
    CHECK(fixture.tick() == ai::status::success);
    CHECK(counts()["c"].starts == 3);

    fixture.load(R"({"type": "cooldown", "seconds": 1, "child": )" + probe("d") + "}");
    fixture.board().set("d_answer", std::string{"success"});
    CHECK(fixture.tick(0.25f) == ai::status::success);
    CHECK(fixture.tick(0.25f) == ai::status::failure);
    CHECK(fixture.tick(0.5f) == ai::status::failure);
    CHECK(fixture.tick(0.5f) == ai::status::success);
    CHECK(counts()["d"].starts == 2);

    fixture.load(R"({"type": "timeout", "seconds": 1, "child": )" + probe("e") + "}");
    CHECK(fixture.tick(0.5f) == ai::status::running);
    CHECK(fixture.tick(0.5f) == ai::status::running);
    CHECK(fixture.tick(0.5f) == ai::status::failure);
    CHECK(counts()["e"].stops == 1);

    fixture.load(R"({"type": "wait", "seconds": 1})");
    CHECK(fixture.tick(0.5f) == ai::status::running);
    CHECK(fixture.tick(0.5f) == ai::status::running);
    CHECK(fixture.tick(0.5f) == ai::status::success);
}

TEST_CASE("behavior tree: a parallel finishes by its policy and stops the children still running")
{
    tree_fixture fixture;
    const std::string children = "[" + probe("p") + "," + probe("q") + "]";
    fixture.load(R"({"type": "parallel", "children": )" + children + "}");
    fixture.board().set("p_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::running);
    fixture.board().set("q_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::success);
    CHECK(counts()["p"].starts == 1);

    fixture.load(R"({"type": "parallel", "success": "one", "children": )" + children + "}");
    fixture.board().set("p_answer", std::string{"running"});
    fixture.board().set("q_answer", std::string{"running"});
    CHECK(fixture.tick() == ai::status::running);
    fixture.board().set("p_answer", std::string{"success"});
    CHECK(fixture.tick() == ai::status::success);
    CHECK(counts()["q"].stops == 1);
}

TEST_CASE("behavior tree: the built-in leaves set, clear and compare blackboard keys, and a missing leaf fails")
{
    tree_fixture fixture;
    fixture.load(R"({"type": "sequence", "children": [
        {"type": "task", "task": "set", "args": {"key": "alarm", "value": 3}},
        {"type": "condition", "condition": "compare", "args": {"key": "alarm", "op": ">=", "value": 3}},
        {"type": "condition", "condition": "compare", "args": {"key": "mode", "op": "==", "value": "patrol"}},
        {"type": "condition", "condition": "flag", "args": {"key": "armed"}},
        {"type": "task", "task": "clear", "args": {"key": "mode"}}
    ]})",
                 R"({"mode": "patrol", "armed": true})");
    CHECK(fixture.board().get_string("mode") == "patrol");
    CHECK(fixture.tick() == ai::status::success);
    CHECK(fixture.board().get_number("alarm") == doctest::Approx(3.0));
    CHECK_FALSE(fixture.board().has("mode"));
    CHECK(fixture.tick() == ai::status::failure);

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    fixture.load(R"({"type": "task", "task": "no_such_task"})");
    CHECK(fixture.tick() == ai::status::failure);
    CHECK(ai::has_task("set"));
    CHECK(ai::has_condition("compare"));
    CHECK_FALSE(ai::has_task("no_such_task"));
}

TEST_CASE("behavior tree: the registry names its tasks and conditions, the built-in ones included, in order")
{
    const auto contains = [](const std::vector<std::string>& names, std::string_view name)
    { return std::find(names.begin(), names.end(), name) != names.end(); };
    std::vector<std::string> tasks = ai::task_names();
    std::vector<std::string> conditions = ai::condition_names();
    for (const char* name : {"set", "clear", "log", "run_query"})
    {
        CHECK_MESSAGE(contains(tasks, name), name);
    }
    for (const char* name : {"is_set", "compare"})
    {
        CHECK_MESSAGE(contains(conditions, name), name);
    }
    CHECK(std::is_sorted(tasks.begin(), tasks.end()));
    CHECK(std::is_sorted(conditions.begin(), conditions.end()));
    CHECK_FALSE(contains(tasks, "is_set"));
    CHECK_FALSE(contains(conditions, "set"));

    ai::register_task("names_test_task",
                      [](const assets::behavior_tree_node&) -> std::unique_ptr<ai::task> { return nullptr; });
    ai::register_condition("names_test_condition", [](ai::task_context&) { return true; });
    CHECK(contains(ai::task_names(), "names_test_task"));
    CHECK(contains(ai::condition_names(), "names_test_condition"));
    CHECK(ai::task_names().size() == tasks.size() + 1);
    CHECK(ai::unregister_task("names_test_task"));
    CHECK(ai::unregister_condition("names_test_condition"));
    CHECK(ai::task_names() == tasks);
    CHECK(ai::condition_names() == conditions);
}

TEST_CASE("behavior tree: a blackboard holds values by key, and a node it holds reads as gone once destroyed")
{
    tree_fixture fixture;
    ai::blackboard board;
    const std::uint64_t before = board.version();
    board.set("speed", 2.5);
    board.set("name", std::string{"guard"});
    board.set("home", core::math::vec3{1.0f, 2.0f, 3.0f});
    CHECK(board.version() > before);
    CHECK(board.get_number("speed") == doctest::Approx(2.5));
    CHECK(board.get_string("name") == "guard");
    CHECK(board.get_position("home")->y == doctest::Approx(2.0f));
    CHECK_FALSE(board.get_position("speed").has_value());
    board.set("speed", std::monostate{});
    CHECK_FALSE(board.has("speed"));
    CHECK(ai::describe(*board.find("home")) == "(1, 2, 3)");

    runtime::node& target = fixture.scenes.persistent_scene().create_node(core::string_id{"thief"});
    target.transform.set_position(core::math::vec3{5.0f, 0.0f, 0.0f});
    fixture.scenes.propagate_transforms();
    board.set("target", target.handle());
    CHECK(board.has("target"));
    CHECK(board.get_node("target") == &target);
    CHECK(board.get_position("target")->x == doctest::Approx(5.0f));
    CHECK(ai::describe(*board.find("target")) == "node 'thief'");
    fixture.scenes.persistent_scene().destroy_node(target);
    fixture.scenes.apply_deferred();
    CHECK_FALSE(board.has("target"));
    CHECK(board.get_node("target") == nullptr);

    const std::weak_ptr<ai::blackboard* const> weak = [&]
    {
        ai::blackboard scoped;
        return scoped.weak_self();
    }();
    CHECK(weak.expired());
}

TEST_CASE("behavior tree: the component runs its tree in every enabled scene, and stops it when disabled")
{
    tree_fixture fixture;
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": )" + probe("run") + "}", "test", &error);
    REQUIRE(tree.has_value());
    auto* component = fixture.owner->add_component(
        runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
    REQUIRE(component != nullptr);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["run"].starts == 1);
    CHECK(counts()["run"].updates == 1);
    REQUIRE(component->instance() != nullptr);
    CHECK(component->instance()->ticks() == 2);

    component->set_enabled(false);
    CHECK(counts()["run"].stops == 1);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->ticks() == 2);

    component->set_enabled(true);
    fixture.owner->set_active(false);
    CHECK(counts()["run"].stops == 1);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->ticks() == 2);
    fixture.owner->set_active(true);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["run"].starts == 2);

    // Destroying it stops the running task.
    fixture.scenes.persistent_scene().destroy_node(*fixture.owner);
    fixture.scenes.apply_deferred();
    CHECK(counts()["run"].stops == 2);
    fixture.owner = &fixture.scenes.persistent_scene().create_node(core::string_id{"agent"});

    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"behavior_tree"});
    REQUIRE(type != nullptr);
    const runtime::field_info* field = type->find_field("tree");
    REQUIRE(field != nullptr);
    CHECK(field->kind == runtime::field_kind::asset_ref);
    CHECK(field->asset_type == "behavior_tree");
    CHECK(type->find_field("enabled") != nullptr);
}

TEST_CASE("behavior tree: a tree file loads by path, shared while held")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file(
        "guard.btree.json",
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "wait", "seconds": 1}})");
    const std::string path = core::os::path_to_utf8(file);
    std::string error;
    const auto first = ai::load_behavior_tree(path, nullptr, &error);
    REQUIRE_MESSAGE(first != nullptr, error);
    CHECK(ai::load_behavior_tree(path) == first);
    CHECK(ai::load_behavior_tree(path + ".missing", nullptr, &error) == nullptr);
    CHECK_FALSE(error.empty());
    CHECK(ai::load_behavior_tree("0123456789abcdef0123456789abcdef", nullptr, &error) == nullptr);
    CHECK(error.find("no asset database") != std::string::npos);
}

namespace
{
    // A task that, as it starts, does to its own tree's component what its
    // "do" argument says: "replace" it with a wait, "halt" it or "disable"
    // it; counted as "meddle".
    struct meddle_task final : ai::task
    {
        ai::status start(ai::task_context& context) override
        {
            ++counts()["meddle"].starts;
            auto* component = context.owner.get_component<runtime::behavior_tree_component>();
            const std::string action = context.arg_string("do");
            if (action == "replace")
            {
                std::string error;
                const std::optional<assets::behavior_tree> wait = assets::parse_behavior_tree(
                    R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "wait", "name": "idle", "seconds": 5}})",
                    "test",
                    &error);
                component->set_tree(std::make_shared<const assets::behavior_tree>(*wait));
            }
            else if (action == "halt")
            {
                component->halt();
            }
            else if (action == "disable")
            {
                component->set_enabled(false);
            }
            return ai::status::running;
        }

        ai::status update(ai::task_context&) override
        {
            ++counts()["meddle"].updates;
            return ai::status::running;
        }

        void stop(ai::task_context&) override
        {
            ++counts()["meddle"].stops;
        }
    };

    std::unique_ptr<ai::task> make_plain(const assets::behavior_tree_node&)
    {
        return std::make_unique<probe_task>("plain");
    }

    bool plain_check(ai::task_context&)
    {
        return true;
    }

    // A tree built in code from @p nodes.
    std::shared_ptr<const assets::behavior_tree> tree_of(std::vector<assets::behavior_tree_node> nodes)
    {
        auto tree = std::make_shared<assets::behavior_tree>();
        tree->nodes = std::move(nodes);
        return tree;
    }

    assets::behavior_tree_node node_of(assets::behavior_node_type type, std::vector<std::uint32_t> children = {})
    {
        assets::behavior_tree_node made;
        made.type = type;
        made.leaf = "probe";
        made.children = std::move(children);
        return made;
    }
} // namespace

TEST_CASE("behavior tree: a leaf that replaces, halts or disables its own tree has it done as the tick ends")
{
    tree_fixture fixture;
    ai::register_task("meddle", [](const assets::behavior_tree_node&) { return std::make_unique<meddle_task>(); });
    const auto tree_doing = [](const std::string& action)
    {
        std::string error;
        const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
            R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "sequence", "name": "root", "children": [
                {"type": "task", "task": "meddle", "name": "meddle", "args": {"do": ")" +
                action + R"("}}]}})",
            "test",
            &error);
        REQUIRE_MESSAGE(tree.has_value(), error);
        return std::make_shared<const assets::behavior_tree>(*tree);
    };

    // Replaced: the tick ends on the old instance, which is then stopped and dropped.
    auto* component = fixture.owner->add_component(runtime::behavior_tree_component{tree_doing("replace")});
    REQUIRE(component != nullptr);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["meddle"].starts == 1);
    CHECK(counts()["meddle"].stops == 1);
    REQUIRE(component->instance() != nullptr);
    CHECK(component->tree()->nodes.front().name == "idle");
    CHECK(component->instance()->ticks() == 0);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->last_status() == ai::status::running);

    // Halted: the leaf is stopped as the tick ends, and starts again on the next.
    counts().clear();
    component->set_tree(tree_doing("halt"));
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["meddle"].starts == 1);
    CHECK(counts()["meddle"].stops == 1);
    CHECK(component->instance()->active_path().empty());
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["meddle"].starts == 2);

    // Disabled: stopped as the tick ends, and not ticked again.
    counts().clear();
    component->set_tree(tree_doing("disable"));
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["meddle"].stops == 1);
    CHECK_FALSE(component->enabled());
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(component->instance()->ticks() == 1);

    // A tick asked for while it ticks does nothing.
    CHECK_FALSE(component->instance()->busy());
    ai::unregister_task("meddle");
}

TEST_CASE("behavior tree: a tree built in code that is not a tree is refused")
{
    using type = assets::behavior_node_type;
    CHECK_NOTHROW(
        ai::tree_instance{tree_of({node_of(type::sequence, {1, 2}), node_of(type::task), node_of(type::task)})});
    CHECK_THROWS_AS(ai::tree_instance{tree_of({})}, std::invalid_argument);
    CHECK_THROWS_AS(ai::tree_instance{nullptr}, std::invalid_argument);
    // A child before its parent: a cycle back to the root.
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::sequence, {1}), node_of(type::selector, {0})})},
                    std::invalid_argument);
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::sequence, {1}), node_of(type::sequence, {1})})},
                    std::invalid_argument);
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::sequence, {7})})}, std::invalid_argument);
    // Two parents of one node.
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::sequence, {1, 2}),
                                               node_of(type::inverter, {3}),
                                               node_of(type::inverter, {3}),
                                               node_of(type::task)})},
                    std::invalid_argument);
    // A decorator without exactly one child, a leaf or a wait with one.
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::inverter)})}, std::invalid_argument);
    CHECK_THROWS_AS(
        ai::tree_instance{tree_of({node_of(type::repeat, {1, 2}), node_of(type::task), node_of(type::task)})},
        std::invalid_argument);
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::task, {1}), node_of(type::task)})}, std::invalid_argument);
    CHECK_THROWS_AS(ai::tree_instance{tree_of({node_of(type::wait, {1}), node_of(type::task)})}, std::invalid_argument);
}

TEST_CASE("behavior tree: a library's leaves are stopped and dropped from its trees and the registry as it unloads")
{
    tree_fixture fixture;
    ai::register_task("plain_task", &make_plain);
    ai::register_condition("plain_check", &plain_check);
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "sequence", "children": [
            {"type": "condition", "condition": "plain_check"},
            {"type": "task", "task": "plain_task"}]}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    auto* component = fixture.owner->add_component(
        runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
    REQUIRE(component != nullptr);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(counts()["plain"].starts == 1);

    // The "library": the two functions and the task's type.
    const auto in_image = [](const void* address)
    {
        return address == reinterpret_cast<const void*>(&make_plain) ||  // NOLINT(*-reinterpret-cast)
               address == reinterpret_cast<const void*>(&plain_check) || // NOLINT(*-reinterpret-cast)
               address == &typeid(probe_task);
    };
    ai::tree_instance& instance = *component->instance();
    CHECK(instance.holds_code(in_image));
    runtime::engine_services services;
    services.scenes = &fixture.scenes;
    CHECK(runtime::code_left_in_image(services, in_image).empty());
    CHECK(counts()["plain"].stops == 1);
    CHECK_FALSE(instance.holds_code(in_image));

    // A tree shared by a pointer the library's code made holds the library:
    // its control block's virtual table, read as the engine reads it.
    std::array<const void*, 2> words{};
    // NOLINTNEXTLINE(bugprone-undefined-memory-manipulation,bugprone-multi-level-implicit-pointer-conversion)
    std::memcpy(words.data(), static_cast<const void*>(&component->tree()), sizeof(words));
    const void* table = nullptr;
    // NOLINTNEXTLINE(bugprone-multi-level-implicit-pointer-conversion)
    std::memcpy(&table, words[1], sizeof(table));
    const std::vector<std::string> left =
        runtime::code_left_in_image(services, [table](const void* address) { return address == table; });
    REQUIRE(left.size() == 1);
    CHECK(left.front().find("behaviour tree of node 'agent'") != std::string::npos);
    CHECK(runtime::code_left_in_image(services, [](const void*) { return false; }).empty());

    // Its registrations go; the leaves fail until a build registers them again.
    std::vector<std::string> held;
    ai::leaf_registry::instance().visit_code(
        [&](const void* code, std::string_view holder)
        {
            if (in_image(code))
            {
                held.emplace_back(holder);
            }
        });
    CHECK(held.size() == 2);
    CHECK(ai::leaf_registry::instance().forget(in_image) == 2);
    CHECK_FALSE(ai::has_task("plain_task"));
    CHECK_FALSE(ai::has_condition("plain_check"));
    CHECK(ai::has_task("set"));
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    }
    CHECK(instance.last_status() == ai::status::failure);
    ai::register_task("plain_task", &make_plain);
    ai::register_condition("plain_check", &plain_check);
    runtime::tick_behavior_trees(fixture.scenes, 0.25f);
    CHECK(instance.last_status() == ai::status::running);
    CHECK(counts()["plain"].starts == 2);
    ai::unregister_task("plain_task");
    ai::unregister_condition("plain_check");
}
