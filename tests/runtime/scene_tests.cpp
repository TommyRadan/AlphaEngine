// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

#include <core/math/vec3.hpp>
#include <core/time.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

// A scene needs neither a renderer nor an engine: it is built on its own here, with plain components whose hooks
// call back into the test. Structural changes from inside a hook go through the scene's deferred commands only,
// as the scene requires (an immediate one asserts in a Debug build).

namespace
{
    using event_log = std::vector<std::string>;

    // Logs its per-step and per-frame hooks and runs the test's callbacks from them.
    struct hook_component
    {
        std::string tag;
        event_log* log{nullptr};
        std::function<void(runtime::node&)> fixed;
        std::function<void(runtime::node&)> frame;

        void on_fixed_update(runtime::node& owner)
        {
            log->push_back("fixed:" + tag);
            if (fixed)
            {
                fixed(owner);
            }
        }

        void on_update(runtime::node& owner)
        {
            log->push_back("update:" + tag);
            if (frame)
            {
                frame(owner);
            }
        }
    };

    // A second hook type, to show the per-type dispatch order: it declares an order after the default.
    struct second_hook_component
    {
        static constexpr int update_order = runtime::component_order::behaviors + 10;

        std::string tag;
        event_log* log{nullptr};

        void on_update(runtime::node&)
        {
            log->push_back("second:" + tag);
        }
    };

    // Declares an order before the default, for both hooks.
    struct early_hook_component
    {
        static constexpr int update_order = runtime::component_order::behaviors - 10;

        std::string tag;
        event_log* log{nullptr};

        void on_fixed_update(runtime::node&)
        {
            log->push_back("early_fixed:" + tag);
        }

        void on_update(runtime::node&)
        {
            log->push_back("early:" + tag);
        }
    };

    // Declares no order, like hook_component: the two run in an order fixed by their types.
    struct peer_hook_component
    {
        std::string tag;
        event_log* log{nullptr};

        void on_update(runtime::node&)
        {
            log->push_back("peer:" + tag);
        }
    };

    // Moves its node in on_update, at the behaviours' order, as a behaviour moving its node would.
    struct mover_component
    {
        static constexpr int update_order = runtime::component_order::behaviors;

        core::math::vec3 target{0.0f, 0.0f, 0.0f};

        void on_update(runtime::node& owner)
        {
            owner.transform.set_position(target);
        }
    };

    // Logs the lifetime hooks the store dispatches.
    struct lifetime_component
    {
        std::string tag;
        event_log* log{nullptr};

        void on_attach(runtime::node&)
        {
            log->push_back("attach:" + tag);
        }

        void on_destroy()
        {
            log->push_back("destroy:" + tag);
        }

        void on_active_changed(runtime::node&, bool active)
        {
            log->push_back(std::string{active ? "show:" : "hide:"} + tag);
        }
    };

    // Logs a behaviour's lifecycle hooks. Only those that run without the engine are reached here: a behaviour's
    // update hooks read the engine's clock.
    struct logging_behavior : runtime::behavior
    {
        logging_behavior(std::string tag, event_log* log) : tag{std::move(tag)}, log{log} {}

        void on_enable() override
        {
            log->push_back("enable:" + tag);
        }

        void on_disable() override
        {
            log->push_back("disable:" + tag);
        }

        void on_destroy() override
        {
            log->push_back("behavior_destroy:" + tag);
        }

        std::string tag;
        event_log* log;
    };

    // Counts its fixed steps.
    struct fixed_counter_component
    {
        int* steps{nullptr};

        void on_fixed_update(runtime::node&)
        {
            ++*steps;
        }
    };

    // One distinct component type per N, to give a node many types at once.
    template<int N>
    struct numbered_component
    {
        int value{N};
    };

    template<int... N>
    void add_numbered(runtime::node& owner, std::integer_sequence<int, N...>)
    {
        (owner.add_component(numbered_component<N>{}), ...);
    }

    template<int... N>
    bool all_numbered_found(runtime::node& owner, std::integer_sequence<int, N...>)
    {
        return ((owner.get_component<numbered_component<N>>() != nullptr &&
                 owner.get_component<numbered_component<N>>()->value == N) &&
                ...);
    }

    std::size_t count_of(const event_log& log, const std::string& entry)
    {
        return static_cast<std::size_t>(std::count(log.begin(), log.end(), entry));
    }

    struct scene_fixture
    {
        scene_fixture()
        {
            scene.init();
        }

        ~scene_fixture()
        {
            scene.quit();
        }

        scene_fixture(const scene_fixture&) = delete;
        scene_fixture& operator=(const scene_fixture&) = delete;

        runtime::node& node(const char* name, runtime::node* parent = nullptr)
        {
            return scene.create_node(core::string_id{name}, parent);
        }

        hook_component* hook(runtime::node& owner, std::string tag)
        {
            return owner.add_component(hook_component{std::move(tag), &log, {}, {}});
        }

        runtime::scene scene;
        event_log log;
    };
} // namespace

TEST_CASE("scene: hooks run one component type at a time, parents before children")
{
    scene_fixture fixture;
    runtime::node& a = fixture.node("a");
    runtime::node& b = fixture.node("b");
    runtime::node& a1 = fixture.node("a1", &a);

    // Attached child first: the walk, not the attach order, decides who runs first.
    fixture.hook(a1, "a1");
    a1.add_component(second_hook_component{"a1", &fixture.log});
    fixture.hook(b, "b");
    fixture.hook(a, "a");

    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:a", "update:a1", "update:b", "second:a1"});

    fixture.log.clear();
    fixture.scene.fixed_update();
    CHECK(fixture.log == event_log{"fixed:a", "fixed:a1", "fixed:b"});
}

TEST_CASE("scene: component types run their hooks by declared order, whatever order they were added in")
{
    scene_fixture fixture;
    runtime::node& a = fixture.node("a");
    runtime::node& b = fixture.node("b");

    // Node a gets its types latest-first, node b earliest-first.
    a.add_component(second_hook_component{"a", &fixture.log});
    fixture.hook(a, "a");
    a.add_component(early_hook_component{"a", &fixture.log});
    b.add_component(early_hook_component{"b", &fixture.log});
    fixture.hook(b, "b");
    b.add_component(second_hook_component{"b", &fixture.log});

    fixture.scene.update();
    CHECK(fixture.log == event_log{"early:a", "early:b", "update:a", "update:b", "second:a", "second:b"});

    fixture.log.clear();
    fixture.scene.fixed_update();
    CHECK(fixture.log == event_log{"early_fixed:a", "early_fixed:b", "fixed:a", "fixed:b"});

    // update_subtree, driving one node by hand, keeps the same type order.
    fixture.log.clear();
    a.update_subtree();
    CHECK(fixture.log == event_log{"early:a", "update:a", "second:a"});
}

TEST_CASE("scene: types of equal order run in the same order in every scene, whatever order they were added in")
{
    scene_fixture first;
    runtime::node& one = first.node("node");
    first.hook(one, "x");
    one.add_component(peer_hook_component{"x", &first.log});
    first.scene.update();

    scene_fixture second;
    runtime::node& two = second.node("node");
    two.add_component(peer_hook_component{"x", &second.log});
    second.hook(two, "x");
    second.scene.update();

    REQUIRE(first.log.size() == 2);
    CHECK(first.log == second.log);
}

TEST_CASE("scene: a light on a node moved in on_update follows it in the same frame, whatever order they were added")
{
    for (const bool light_first : {true, false})
    {
        CAPTURE(light_first);
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        scenes.init();
        runtime::node& lamp = scenes.persistent_scene().create_node(core::string_id{"lamp"});

        const core::math::vec3 target{3.0f, -2.0f, 5.0f};
        auto add_light = [&]
        { lamp.add_component(runtime::light_component{std::make_unique<rendering_engine::point_light>()}); };
        if (light_first)
        {
            add_light();
        }
        lamp.add_component(mover_component{target});
        if (!light_first)
        {
            add_light();
        }

        // One frame, as the scheduler runs it: the update, the propagation, then the extraction.
        scenes.update();
        scenes.apply_deferred();
        scenes.propagate_transforms();
        runtime::extract_render_proxies(scenes);

        REQUIRE(world.enabled_lights().size() == 1);
        const rendering_engine::light_proxy* proxy = world.light(world.enabled_lights().front());
        REQUIRE(proxy != nullptr);
        CHECK(proxy->position.x == doctest::Approx(target.x));
        CHECK(proxy->position.y == doctest::Approx(target.y));
        CHECK(proxy->position.z == doctest::Approx(target.z));
        scenes.quit();
    }
}

TEST_CASE("scene: a node destroyed from on_update stays until the drain, then goes with its subtree")
{
    scene_fixture fixture;
    runtime::node& victim = fixture.node("victim");
    runtime::node& child = fixture.node("child", &victim);
    fixture.node("survivor");
    victim.add_component(lifetime_component{"victim", &fixture.log});
    child.add_component(lifetime_component{"child", &fixture.log});
    fixture.hook(child, "child");
    fixture.hook(victim, "victim")->frame = [](runtime::node& owner) { owner.scene()->destroy_node(owner); };
    REQUIRE(fixture.scene.node_count() == 3);

    fixture.log.clear();
    fixture.scene.update();
    // The command is queued; nothing has been torn down, and the child still updated in this frame.
    CHECK(fixture.log == event_log{"update:victim", "update:child"});
    CHECK(victim.is_destroy_pending());
    CHECK(fixture.scene.find(core::string_id{"victim"}) == &victim);
    CHECK(fixture.scene.node_count() == 3);
    CHECK(fixture.scene.pending_command_count() == 1);

    fixture.log.clear();
    fixture.scene.apply_deferred();
    CHECK(fixture.scene.find(core::string_id{"victim"}) == nullptr);
    CHECK(fixture.scene.find(core::string_id{"child"}) == nullptr);
    CHECK(fixture.scene.find(core::string_id{"survivor"}) != nullptr);
    CHECK(fixture.scene.node_count() == 1);
    CHECK(fixture.scene.pending_command_count() == 0);
    CHECK(count_of(fixture.log, "destroy:victim") == 1);
    CHECK(count_of(fixture.log, "destroy:child") == 1);
    CHECK(fixture.scene.root.children().size() == 1);

    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.log.empty());
}

TEST_CASE("scene: a node destroyed in a fixed step is gone before the next fixed step")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    CHECK(scene.world() == &world);

    event_log log;
    runtime::node& doomed = scene.create_node(core::string_id{"doomed"});
    runtime::node& watcher = scene.create_node(core::string_id{"watcher"});
    int steps_seen = 0;
    doomed.add_component(lifetime_component{"doomed", &log});
    doomed.add_component(hook_component{"doomed",
                                        &log,
                                        [&](runtime::node& owner)
                                        {
                                            ++steps_seen;
                                            owner.scene()->destroy_node(owner);
                                        },
                                        {}});
    watcher.add_component(hook_component{"watcher", &log, {}, {}});

    // As the scheduler runs a fixed step: the hooks, then the drain in post_physics.
    log.clear();
    scenes.fixed_update();
    scenes.apply_deferred();
    CHECK(log == event_log{"fixed:doomed", "fixed:watcher", "destroy:doomed"});
    CHECK(scene.find(core::string_id{"doomed"}) == nullptr);

    log.clear();
    scenes.fixed_update();
    scenes.apply_deferred();
    CHECK(log == event_log{"fixed:watcher"});
    CHECK(steps_seen == 1);

    scenes.quit();
}

TEST_CASE("scene: a destroy request for a node already pending is ignored")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scene_fixture fixture;
    runtime::node& target = fixture.node("target");
    target.add_component(lifetime_component{"target", &fixture.log});
    fixture.hook(target, "target")->frame = [](runtime::node& owner)
    {
        owner.scene()->destroy_node(owner);
        owner.scene()->destroy_node(owner);
    };

    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.scene.pending_command_count() == 1);
    fixture.scene.apply_deferred();
    CHECK(count_of(fixture.log, "destroy:target") == 1);
    CHECK(fixture.scene.node_count() == 0);
}

TEST_CASE("scene: a reparent queued from a hook applies at the drain, and the pose follows the new parent")
{
    scene_fixture fixture;
    runtime::node& home = fixture.node("home");
    runtime::node& target = fixture.node("target");
    runtime::node& mover = fixture.node("mover", &home);
    target.transform.set_position(core::math::vec3{10.0f, 0.0f, 0.0f});
    mover.transform.set_position(core::math::vec3{1.0f, 2.0f, 3.0f});
    fixture.hook(mover, "mover")->frame = [&target](runtime::node& owner)
    { owner.scene()->defer_reparent(owner, &target); };

    fixture.scene.update();
    CHECK(mover.parent() == &home);
    CHECK(mover.world_position().x == doctest::Approx(1.0f));

    fixture.scene.apply_deferred();
    CHECK(mover.parent() == &target);
    CHECK(home.children().empty());
    REQUIRE(target.children().size() == 1);
    CHECK(target.children().front() == &mover);
    // The local pose is kept, so the world pose is now relative to the new parent.
    fixture.scene.propagate_transforms();
    CHECK(mover.world_position().x == doctest::Approx(11.0f));
    CHECK(mover.world_position().y == doctest::Approx(2.0f));
    CHECK(mover.world_position().z == doctest::Approx(3.0f));
}

TEST_CASE("scene: a node detached by a queued reparent to null leaves the scene's walks")
{
    scene_fixture fixture;
    runtime::node& loner = fixture.node("loner");
    int frames = 0;
    fixture.hook(loner, "loner")->frame = [&frames](runtime::node& owner)
    {
        ++frames;
        owner.scene()->defer_reparent(owner, nullptr);
    };

    fixture.scene.update();
    fixture.scene.apply_deferred();
    CHECK(loner.parent() == nullptr);
    CHECK(fixture.scene.root.children().empty());

    // Still owned by the scene (and findable), but no longer walked.
    CHECK(fixture.scene.find(core::string_id{"loner"}) == &loner);
    fixture.scene.update();
    CHECK(frames == 1);
}

TEST_CASE("scene: a deactivation queued from a hook applies at the drain and freezes the subtree")
{
    scene_fixture fixture;
    runtime::node& switcher = fixture.node("switcher");
    runtime::node& target = fixture.node("target");
    runtime::node& child = fixture.node("child", &target);
    target.add_component(lifetime_component{"target", &fixture.log});
    child.add_component(lifetime_component{"child", &fixture.log});
    fixture.hook(target, "target");
    fixture.hook(child, "child");
    fixture.hook(switcher, "switcher")->frame = [&target](runtime::node& owner)
    { owner.scene()->defer_set_active(target, false); };

    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:switcher", "update:target", "update:child"});
    CHECK(target.is_active());

    fixture.log.clear();
    fixture.scene.apply_deferred();
    CHECK_FALSE(target.is_active());
    CHECK_FALSE(target.is_effective_active());
    CHECK(child.is_active());
    CHECK_FALSE(child.is_effective_active());
    CHECK(fixture.log == event_log{"hide:target", "hide:child"});

    // Disabled subtrees are not updated.
    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:switcher"});

    // Re-enabled from outside a traversal, the subtree shows and updates again.
    fixture.hook(switcher, "switcher");
    fixture.log.clear();
    target.set_active(true);
    CHECK(fixture.log == event_log{"show:target", "show:child"});
    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:switcher", "update:target", "update:child"});
}

TEST_CASE("scene: a component removal queued from a hook applies at the drain")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.node("owner");
    owner.add_component(lifetime_component{"owner", &fixture.log});
    fixture.hook(owner, "owner")->frame = [](runtime::node& self)
    { self.scene()->defer_remove_component<lifetime_component>(self); };

    fixture.log.clear();
    fixture.scene.update();
    CHECK(owner.has_component<lifetime_component>());
    CHECK(count_of(fixture.log, "destroy:owner") == 0);

    fixture.scene.apply_deferred();
    CHECK_FALSE(owner.has_component<lifetime_component>());
    CHECK(owner.has_component<hook_component>());
    CHECK(count_of(fixture.log, "destroy:owner") == 1);
    CHECK(fixture.scene.components.count<lifetime_component>() == 0);
}

TEST_CASE("scene: queued commands run in queue order, including those a command queues")
{
    scene_fixture fixture;
    runtime::scene& scene = fixture.scene;
    event_log order;
    scene.defer([&] { order.push_back("first"); });
    scene.defer(
        [&]
        {
            order.push_back("second");
            scene.defer([&] { order.push_back("queued by second"); });
        });
    scene.defer([&] { order.push_back("third"); });
    CHECK(scene.pending_command_count() == 3);
    CHECK(order.empty());

    scene.apply_deferred();
    CHECK(order == event_log{"first", "second", "third", "queued by second"});
    CHECK(scene.pending_command_count() == 0);
}

TEST_CASE("scene: a reparent and a destroy queued together apply in that order")
{
    scene_fixture fixture;
    runtime::node& a = fixture.node("a");
    runtime::node& b = fixture.node("b");
    runtime::node& moved = fixture.node("moved");
    moved.add_component(lifetime_component{"moved", &fixture.log});
    fixture.hook(moved, "moved")->frame = [&a](runtime::node& owner)
    {
        owner.scene()->defer_reparent(owner, &a);
        owner.scene()->destroy_node(a);
    };

    fixture.log.clear();
    fixture.scene.update();
    fixture.scene.apply_deferred();
    // The node had moved under a by the time a was destroyed, so it went with it.
    CHECK(fixture.scene.find(core::string_id{"moved"}) == nullptr);
    CHECK(count_of(fixture.log, "destroy:moved") == 1);
    CHECK(fixture.scene.find(core::string_id{"b"}) == &b);
    CHECK(fixture.scene.node_count() == 1);
}

TEST_CASE("scene: a node created during an update is linked under its parent at the drain")
{
    scene_fixture fixture;
    runtime::node* spawned = nullptr;
    runtime::node& spawner = fixture.node("spawner");
    fixture.hook(spawner, "spawner")->frame = [&spawned](runtime::node& owner)
    {
        if (spawned == nullptr)
        {
            spawned = &owner.scene()->create_node(core::string_id{"spawned"}, &owner);
        }
    };

    fixture.scene.update();
    REQUIRE(spawned != nullptr);
    // It exists, and the scene can find it, but it is not linked yet.
    CHECK(fixture.scene.find(core::string_id{"spawned"}) == spawned);
    CHECK(spawned->parent() == nullptr);
    CHECK(spawner.children().empty());

    fixture.scene.apply_deferred();
    CHECK(spawned->parent() == &spawner);
    REQUIRE(spawner.children().size() == 1);
    CHECK(spawner.children().front() == spawned);

    // Linked, it can take components and is walked like any other node.
    fixture.hook(*spawned, "spawned");
    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:spawner", "update:spawned"});
}

TEST_CASE("scene: apply_deferred from inside a traversal leaves the queue for the next drain")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scene_fixture fixture;
    runtime::node& target = fixture.node("target");
    std::size_t pending_after_inner_drain = 0;
    fixture.hook(target, "target")->frame = [&](runtime::node& owner)
    {
        owner.scene()->defer_set_active(owner, false);
        owner.scene()->apply_deferred();
        pending_after_inner_drain = owner.scene()->pending_command_count();
    };

    fixture.scene.update();
    CHECK(pending_after_inner_drain == 1);
    CHECK(target.is_active());
    fixture.scene.apply_deferred();
    CHECK_FALSE(target.is_active());
}

TEST_CASE("scene: quit destroys every node's components once")
{
    event_log log;
    {
        runtime::scene scene;
        scene.init();
        runtime::node& parent = scene.create_node(core::string_id{"parent"});
        runtime::node& child = scene.create_node(core::string_id{"child"}, &parent);
        parent.add_component(lifetime_component{"parent", &log});
        child.add_component(lifetime_component{"child", &log});
        scene.quit();
        CHECK(count_of(log, "destroy:parent") == 1);
        CHECK(count_of(log, "destroy:child") == 1);
        CHECK(scene.node_count() == 0);
        CHECK(scene.root.children().empty());
    }
    CHECK(count_of(log, "destroy:parent") == 1);
    CHECK(count_of(log, "destroy:child") == 1);
}

TEST_CASE("scene: component type ids are dense, stable and name their type")
{
    const uint32_t first = runtime::component_type_id<numbered_component<100>>();
    const uint32_t second = runtime::component_type_id<numbered_component<101>>();
    CHECK(first != second);
    CHECK(runtime::component_type_id<numbered_component<100>>() == first);
    CHECK(runtime::component_type_info(first) == std::type_index{typeid(numbered_component<100>)});
    CHECK(runtime::component_type_info(second) == std::type_index{typeid(numbered_component<101>)});
    CHECK(runtime::component_type_info(0xffffffffu) == std::type_index{typeid(void)});
}

TEST_CASE("scene: a forgotten component type keeps its id and takes the type information of the next binary to name it")
{
    const uint32_t kept = runtime::component_type_id<numbered_component<102>>();
    const uint32_t forgotten = runtime::component_type_id<numbered_component<103>>();
    const core::type_key key = runtime::component_type_key(forgotten);

    // As before a module library unloads: only the type it holds goes.
    const std::size_t count = runtime::forget_component_types([](const std::type_info& type)
                                                              { return type == typeid(numbered_component<103>); });
    CHECK(count == 1);
    CHECK(runtime::component_type_info(forgotten) == std::type_index{typeid(void)});
    CHECK(runtime::component_type_key(forgotten) == key);
    CHECK(runtime::component_type_info(kept) == std::type_index{typeid(numbered_component<102>)});

    // The library's next build names it again and gets the same id.
    CHECK(runtime::detail::register_component_type(typeid(numbered_component<103>),
                                                   &runtime::detail::new_component_pool<numbered_component<103>>) ==
          forgotten);
    CHECK(runtime::component_type_info(forgotten) == std::type_index{typeid(numbered_component<103>)});
    CHECK(runtime::forget_component_types([](const std::type_info&) { return false; }) == 0);
}

TEST_CASE("scene: a node with many component types finds each one by its type and keeps their order")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.node("owner");
    const auto many = std::make_integer_sequence<int, 40>{};
    add_numbered(owner, many);
    CHECK(all_numbered_found(owner, many));
    CHECK(owner.component_types().size() == 40);
    CHECK(owner.component_types().front() == std::type_index{typeid(numbered_component<0>)});
    CHECK_FALSE(owner.has_component<lifetime_component>());
    CHECK(owner.get_component<lifetime_component>() == nullptr);

    // Removing one leaves the others where they were; replacing one moves it to the end of the order.
    owner.remove_component<numbered_component<7>>();
    CHECK_FALSE(owner.has_component<numbered_component<7>>());
    CHECK(owner.get_component<numbered_component<7>>() == nullptr);
    CHECK(owner.get_component<numbered_component<8>>()->value == 8);
    owner.add_component(numbered_component<3>{33});
    CHECK(owner.get_component<numbered_component<3>>()->value == 33);
    const std::vector<std::type_index> types = owner.component_types();
    CHECK(types.size() == 39);
    CHECK(types.back() == std::type_index{typeid(numbered_component<3>)});
    CHECK(std::count(types.begin(), types.end(), std::type_index{typeid(numbered_component<3>)}) == 1);

    // A node without any of them finds none.
    runtime::node& other = fixture.node("other");
    CHECK(other.get_component<numbered_component<39>>() == nullptr);
    CHECK_FALSE(other.has_component<numbered_component<0>>());
}

TEST_CASE("scene: a component stays at its address while many more of its type are added")
{
    scene_fixture fixture;
    runtime::node& first = fixture.node("first");
    numbered_component<0>* address = first.add_component(numbered_component<0>{42});
    REQUIRE(address != nullptr);
    for (int i = 0; i < 2000; ++i)
    {
        fixture.node("more").add_component(numbered_component<0>{i});
    }
    CHECK(first.get_component<numbered_component<0>>() == address);
    CHECK(address->value == 42);
}

TEST_CASE("scene: a node created in on_update takes components and a behaviour in the same call")
{
    scene_fixture fixture;
    runtime::node& spawner = fixture.node("spawner");
    runtime::node* spawned = nullptr;
    hook_component* spawned_hook = nullptr;
    lifetime_component* spawned_lifetime = nullptr;
    logging_behavior* spawned_behavior = nullptr;
    fixture.hook(spawner, "spawner")->frame = [&](runtime::node& owner)
    {
        if (spawned != nullptr)
        {
            return;
        }
        runtime::node& projectile = owner.scene()->create_node(core::string_id{"projectile"}, &owner);
        spawned = &projectile;
        spawned_hook = projectile.add_component(hook_component{"projectile", &fixture.log, {}, {}});
        spawned_lifetime = projectile.add_component(lifetime_component{"projectile", &fixture.log});
        spawned_behavior = runtime::add_behavior<logging_behavior>(projectile, "projectile", &fixture.log);
    };

    fixture.scene.update();
    REQUIRE(spawned != nullptr);
    // Everything was attached in the hook, at once, with nothing queued for it.
    REQUIRE(spawned_hook != nullptr);
    REQUIRE(spawned_lifetime != nullptr);
    REQUIRE(spawned_behavior != nullptr);
    CHECK(spawned->get_component<hook_component>() == spawned_hook);
    CHECK(spawned->get_component<lifetime_component>() == spawned_lifetime);
    CHECK(spawned_behavior->is_enabled());
    CHECK(&spawned_behavior->owner() == spawned);
    CHECK(fixture.log == event_log{"update:spawner", "attach:projectile", "enable:projectile"});

    // The drain links the node; its components and behaviour are still the ones the hook added.
    fixture.scene.apply_deferred();
    CHECK(spawned->parent() == &spawner);
    CHECK(spawned->get_component<hook_component>() == spawned_hook);
    CHECK(spawned->get_component<lifetime_component>() == spawned_lifetime);
    CHECK(spawned->get_component<runtime::behavior_component>()->get() == spawned_behavior);
    CHECK(spawned_behavior->is_enabled());
    CHECK_FALSE(spawned_behavior->is_started());

    // Destroying it unwinds what the hook attached, once.
    fixture.scene.destroy_node(*spawned);
    fixture.scene.apply_deferred();
    CHECK(count_of(fixture.log, "destroy:projectile") == 1);
    CHECK(count_of(fixture.log, "disable:projectile") == 1);
    CHECK(count_of(fixture.log, "behavior_destroy:projectile") == 1);
}

TEST_CASE("scene: what a hook adds during an update first runs on the next update")
{
    scene_fixture fixture;
    runtime::node& spawner = fixture.node("spawner");
    runtime::node& target = fixture.node("target");
    fixture.hook(target, "target");
    bool added = false;
    fixture.hook(spawner, "spawner")->frame = [&](runtime::node& owner)
    {
        if (added)
        {
            return;
        }
        added = true;
        // A type the scene has no pool for yet, on a node this walk already reached, and a node of its own.
        target.add_component(second_hook_component{"target", &fixture.log});
        runtime::node& spawned = owner.scene()->create_node(core::string_id{"spawned"});
        spawned.add_component(hook_component{"spawned", &fixture.log, {}, {}});
    };

    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:spawner", "update:target"});

    fixture.scene.apply_deferred();
    fixture.log.clear();
    fixture.scene.update();
    CHECK(fixture.log == event_log{"update:spawner", "update:target", "update:spawned", "second:target"});
}

TEST_CASE("scene: a component a hook adds during a fixed step first runs on the next fixed step")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.node("owner");
    int steps = 0;
    fixture.hook(owner, "owner")->fixed = [&steps](runtime::node& self)
    {
        if (!self.has_component<fixed_counter_component>())
        {
            CHECK(self.add_component(fixed_counter_component{&steps}) != nullptr);
        }
    };

    fixture.scene.fixed_update();
    CHECK(steps == 0);
    fixture.scene.fixed_update();
    CHECK(steps == 1);
}

TEST_CASE("scene: a component a hook adds to its own node during update_subtree waits for the next call")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.node("owner");
    fixture.hook(owner, "owner")->frame = [&fixture](runtime::node& self)
    {
        if (!self.has_component<second_hook_component>())
        {
            self.add_component(second_hook_component{"owner", &fixture.log});
        }
    };

    owner.update_subtree();
    CHECK(fixture.log == event_log{"update:owner"});
    fixture.log.clear();
    owner.update_subtree();
    CHECK(fixture.log == event_log{"update:owner", "second:owner"});
}

TEST_CASE("scene: a scene manager hands its services to every scene it creates")
{
    rendering_engine::render_world world;
    const runtime::engine_services services;
    runtime::scene_manager scenes{world, &services};
    scenes.init();

    CHECK(scenes.persistent_scene().services() == &services);
    runtime::scene& level = scenes.load(core::string_id{"level"}, runtime::load_mode::additive);
    CHECK(level.services() == &services);

    scenes.quit();
}

TEST_CASE("scene: a tool scene stays through a single load, out of reach of a lookup by name and the active role")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();

    runtime::scene& edited = scenes.load(core::string_id{"level"}, runtime::load_mode::single);
    runtime::scene& tool = scenes.load(core::string_id{"editor"}, runtime::load_mode::additive);
    CHECK_FALSE(scenes.is_tool_scene(edited));
    scenes.set_tool_scene(edited, true);
    scenes.set_tool_scene(tool, true);
    CHECK(scenes.is_tool_scene(edited));
    CHECK(scenes.is_tool_scene(tool));
    // Made one, the active scene stays active until a tool names another.
    CHECK(&scenes.active_scene() == &edited);
    // The persistent scene is always the game's.
    scenes.set_tool_scene(scenes.persistent_scene(), true);
    CHECK_FALSE(scenes.is_tool_scene(scenes.persistent_scene()));

    CHECK(scenes.find(core::string_id{"level"}) == nullptr);
    CHECK(scenes.find(core::string_id{"editor"}) == nullptr);
    CHECK_FALSE(scenes.unload(core::string_id{"level"}));

    // A single load of the edited scene's name makes a scene of the game
    // beside it, and unloads only the game's scenes.
    scenes.load(core::string_id{"copy"}, runtime::load_mode::additive);
    runtime::scene& played = scenes.load(core::string_id{"level"}, runtime::load_mode::single);
    CHECK(&played != &edited);
    CHECK(scenes.find(core::string_id{"level"}) == &played);
    CHECK(scenes.find(core::string_id{"copy"}) == nullptr);
    CHECK(&scenes.active_scene() == &played);
    REQUIRE(scenes.scene_count() == 4);
    CHECK(&scenes.scene_at(1) == &edited);
    CHECK(&scenes.scene_at(2) == &tool);
    CHECK(&scenes.scene_at(3) == &played);
    CHECK(scenes.name_at(1) == core::string_id{"level"});

    // The active scene unloaded, its role passes over the tool scenes to the
    // newest scene of the game: here the persistent one.
    scenes.unload(played);
    CHECK(&scenes.active_scene() == &scenes.persistent_scene());

    scenes.set_tool_scene(edited, false);
    CHECK_FALSE(scenes.is_tool_scene(edited));
    CHECK(scenes.find(core::string_id{"level"}) == &edited);
    scenes.load(core::string_id{"level"}, runtime::load_mode::single);
    CHECK(&scenes.active_scene() == &edited);
    CHECK(scenes.scene_count() == 3);

    scenes.quit();
}

TEST_CASE("scene: a scene no engine created has no services")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    CHECK(scenes.persistent_scene().services() == nullptr);
    scenes.quit();

    runtime::scene loose;
    CHECK(loose.services() == nullptr);
}

TEST_CASE("scene: a behaviour reaches the services of its node's scene")
{
    // Reads its services from on_enable, which runs as it is attached to an active node.
    struct services_probe final : runtime::behavior
    {
        explicit services_probe(const runtime::engine_services** out) : seen{out} {}

        const runtime::engine_services** seen;

        void on_enable() override
        {
            *seen = &services();
        }
    };

    rendering_engine::render_world world;
    const runtime::engine_services services;
    runtime::scene_manager scenes{world, &services};
    scenes.init();

    const runtime::engine_services* seen = nullptr;
    runtime::node& holder = scenes.persistent_scene().create_node(core::string_id{"holder"});
    services_probe* probe = runtime::add_behavior<services_probe>(holder, &seen);
    REQUIRE(probe != nullptr);
    CHECK(seen == &services);
    CHECK(&probe->services() == &services);

    scenes.quit();
}

TEST_CASE("scene: a behaviour steps by the clock of its scene's engine, and by zero without one")
{
    // Records the deltas its hooks receive.
    struct delta_probe final : runtime::behavior
    {
        explicit delta_probe(std::vector<double>* out) : seen{out} {}

        std::vector<double>* seen;

        void on_fixed_update(double delta_time) override
        {
            seen->push_back(delta_time);
        }

        void on_update(double delta_time) override
        {
            seen->push_back(delta_time);
        }
    };

    core::time clock{0.125};
    runtime::engine_services services;
    services.time = &clock;

    rendering_engine::render_world world;
    runtime::scene_manager with_engine{world, &services};
    with_engine.init();
    std::vector<double> seen;
    runtime::add_behavior<delta_probe>(with_engine.persistent_scene().create_node(core::string_id{"timed"}), &seen);
    with_engine.fixed_update();
    with_engine.update();
    // A clock that never ticked has a zero frame delta.
    CHECK(seen == std::vector<double>{0.125, 0.0});
    with_engine.quit();

    runtime::scene_manager without_engine{world};
    without_engine.init();
    seen.clear();
    runtime::add_behavior<delta_probe>(without_engine.persistent_scene().create_node(core::string_id{"loose"}), &seen);
    without_engine.fixed_update();
    without_engine.update();
    CHECK(seen == std::vector<double>{0.0, 0.0});
    without_engine.quit();
}
