// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::joint_track;

    // One joint, and clips holding it at x = 0 ("idle") and x = 2 ("walk").
    runtime::animator_component make_animator()
    {
        auto skeleton = std::make_shared<const runtime::animation::skeleton>(
            std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
        const auto hold = [](const char* name, float x)
        {
            joint_track track;
            track.joint = 0;
            track.translation.keys = {{.time = 0.0f, .value = math::vec3{x, 0.0f, 0.0f}},
                                      {.time = 1.0f, .value = math::vec3{x, 0.0f, 0.0f}}};
            return std::make_shared<const animation_clip>(name, std::vector<joint_track>{track});
        };
        return runtime::animator_component{std::move(skeleton), {hold("idle", 0.0f), hold("walk", 2.0f)}};
    }

    std::shared_ptr<const runtime::animation::animation_graph> make_graph()
    {
        std::string error;
        auto graph = runtime::animation::parse_animation_graph(R"({
            "parameters": [ { "name": "speed" }, { "name": "go", "type": "trigger" } ],
            "layers": [ { "name": "base",
                "states": [ { "name": "move", "motion": { "blend_1d": "speed", "children": [
                    { "motion": "idle", "position": 0 }, { "motion": "walk", "position": 1 } ] } },
                            { "name": "walking", "motion": "walk" } ],
                "transitions": [ { "from": "move", "to": "walking", "conditions": [ { "parameter": "go" } ] } ] } ]
        })",
                                                               &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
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

        runtime::scene scene;
    };

    float bone_x(const runtime::node& bone)
    {
        return bone.transform.get_trs().translation.x;
    }
} // namespace

TEST_CASE("animator graph: a graph poses the bound nodes, blended between its last two steps")
{
    scene_fixture fixture;
    runtime::node& bone = fixture.scene.create_node(core::string_id{"bone"});
    runtime::animator_component animator = make_animator();
    CHECK(animator.graph() == nullptr);
    REQUIRE(animator.set_graph(make_graph()));
    REQUIRE(animator.graph() != nullptr);
    animator.bind_node(0, bone);

    animator.apply(1.0);
    CHECK(bone_x(bone) == doctest::Approx(0.0f));

    // The parameter takes effect at the next step; a frame between the steps blends them.
    REQUIRE(animator.graph()->set_float("speed", 1.0f));
    animator.advance(1.0 / 64.0);
    animator.apply(0.5);
    CHECK(bone_x(bone) == doctest::Approx(1.0f));
    animator.apply(1.0);
    CHECK(bone_x(bone) == doctest::Approx(2.0f));
    CHECK(animator.graph()->state_name(0) == "move");
}

TEST_CASE("animator graph: clearing the graph hands the pose back to the clip layers")
{
    scene_fixture fixture;
    runtime::node& bone = fixture.scene.create_node(core::string_id{"bone"});
    runtime::animator_component animator = make_animator();
    animator.bind_node(0, bone);
    REQUIRE(animator.play("walk"));
    REQUIRE(animator.set_graph(make_graph()));

    animator.advance(1.0 / 64.0);
    animator.apply(1.0);
    CHECK(bone_x(bone) == doctest::Approx(0.0f));

    REQUIRE(animator.set_graph(nullptr));
    CHECK(animator.graph() == nullptr);
    animator.advance(1.0 / 64.0);
    animator.apply(1.0);
    CHECK(bone_x(bone) == doctest::Approx(2.0f));
}

TEST_CASE("animator graph: a graph needs a skeleton and a valid graph")
{
    runtime::animator_component empty;
    CHECK_FALSE(empty.set_graph(make_graph()));
    CHECK(empty.graph() == nullptr);

    auto broken = std::make_shared<runtime::animation::animation_graph>();
    broken->layers.push_back({.name = "base"});
    runtime::animator_component animator = make_animator();
    CHECK_FALSE(animator.set_graph(broken));
    CHECK(animator.graph() == nullptr);
}

TEST_CASE("animator graph: a playback snapshot carries the graph and its parameters to a copy")
{
    scene_fixture fixture;
    runtime::node& bone = fixture.scene.create_node(core::string_id{"bone"});
    runtime::animator_component animator = make_animator();
    REQUIRE(animator.set_graph(make_graph()));
    animator.graph()->set_float("speed", 0.5f);
    animator.advance(1.0 / 64.0);

    runtime::animator_component copy = make_animator();
    copy.restore_playback(animator.playback_snapshot());
    REQUIRE(copy.graph() != nullptr);
    CHECK(copy.graph()->parameter("speed") == 0.5f);
    copy.bind_node(0, bone);
    copy.apply(0.0);
    CHECK(bone_x(bone) == doctest::Approx(1.0f));
}

TEST_CASE("animator graph: every animator advances on the job pool, and transitions are emitted after, in walk order")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    constexpr std::size_t count = 64;
    std::vector<runtime::node*> bones;
    for (std::size_t i = 0; i < count; ++i)
    {
        runtime::node& bone = scene.create_node(core::string_id{"bone" + std::to_string(i)});
        runtime::animator_component* animator = bone.add_component(make_animator());
        REQUIRE(animator != nullptr);
        REQUIRE(animator->set_graph(make_graph()));
        animator->bind_node(0, bone);
        animator->graph()->set_float("speed", 0.5f);
        if (i % 2 == 0)
        {
            animator->graph()->set_trigger("go");
        }
        bones.push_back(&bone);
    }
    // The walk the engine's systems visit is built by a scene update.
    scenes.update();

    core::job_pool jobs;
    core::event_bus events;
    const std::thread::id main_thread = std::this_thread::get_id();
    std::vector<runtime::node*> heard;
    bool all_on_main_thread = true;
    std::string entered;
    auto subscription = events.subscribe<runtime::animation_transition_event>(
        [&](const runtime::animation_transition_event& event)
        {
            all_on_main_thread = all_on_main_thread && std::this_thread::get_id() == main_thread;
            heard.push_back(event.owner);
            entered = event.graph->layers[event.transition.layer].states[event.transition.to_state].name;
        });

    runtime::advance_animators(scenes, &jobs, &events, 1.0 / 64.0);

    CHECK(all_on_main_thread);
    CHECK(entered == "walking");
    REQUIRE(heard.size() == count / 2);
    for (std::size_t k = 0; k < heard.size(); ++k)
    {
        CHECK(heard[k] == bones[k * 2]);
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        runtime::animator_component* animator = bones[i]->get_component<runtime::animator_component>();
        REQUIRE(animator != nullptr);
        CHECK(animator->graph()->state_name(0) == (i % 2 == 0 ? "walking" : "move"));
        animator->apply(1.0);
        CHECK(bone_x(*bones[i]) == doctest::Approx(i % 2 == 0 ? 2.0f : 1.0f));
    }

    // A step that takes no transition emits nothing; without a pool the step runs inline.
    heard.clear();
    runtime::advance_animators(scenes, nullptr, &events, 1.0 / 64.0);
    CHECK(heard.empty());
    scenes.quit();
}
