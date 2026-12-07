// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <span>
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
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::clip_event;
    using runtime::animation::joint_track;

    // A clip of one joint held still for @p duration seconds, with @p events.
    std::shared_ptr<const animation_clip> make_clip(const char* name, float duration, std::vector<clip_event> events)
    {
        joint_track track;
        track.joint = 0;
        track.translation.keys = {{.time = 0.0f, .value = math::vec3{0.0f, 0.0f, 0.0f}},
                                  {.time = duration, .value = math::vec3{0.0f, 0.0f, 0.0f}}};
        return std::make_shared<const animation_clip>(name, std::vector<joint_track>{track}, std::move(events));
    }

    std::shared_ptr<const runtime::animation::skeleton> make_skeleton()
    {
        return std::make_shared<const runtime::animation::skeleton>(
            std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
    }

    // A walk of 1 s and a run of 0.5 s, each planting the left foot at its start and the right one halfway.
    std::vector<std::shared_ptr<const animation_clip>> gait_clips()
    {
        return {make_clip("walk", 1.0f, {{0.0f, "footstep", "left"}, {0.5f, "footstep", "right"}}),
                make_clip("run", 0.5f, {{0.0f, "footstep", "left"}, {0.25f, "footstep", "right"}})};
    }

    // "<name>:<data>" of each event crossed from @p from to @p to.
    std::vector<std::string> crossed(const animation_clip& clip, double from, double to, bool loop)
    {
        std::vector<const clip_event*> events;
        clip.collect_events(from, to, loop, events);
        std::vector<std::string> out;
        for (const clip_event* event : events)
        {
            out.push_back(event->name + ":" + event->data);
        }
        return out;
    }

    std::vector<std::string> fired_names(std::span<const runtime::animation::fired_clip_event> fired)
    {
        std::vector<std::string> out;
        for (const runtime::animation::fired_clip_event& event : fired)
        {
            out.push_back(event.clip->name() + ":" + event.event->data);
        }
        return out;
    }

    using names = std::vector<std::string>;
} // namespace

TEST_CASE("animation events: a clip keeps its events in time order, within its duration")
{
    const auto clip = make_clip("walk", 1.0f, {{0.5f, "b", ""}, {2.0f, "late", ""}, {0.0f, "a", ""}, {0.5f, "c", ""}});
    REQUIRE(clip->events().size() == 4);
    CHECK(clip->events()[0].name == "a");
    CHECK(clip->events()[1].name == "b");
    CHECK(clip->events()[2].name == "c");
    CHECK(clip->events()[3].name == "late");
    CHECK(clip->events()[3].time == 1.0f);
}

TEST_CASE("animation events: playing forwards fires what the playhead crosses, from the start of the step")
{
    const auto clip = make_clip("once", 1.0f, {{0.0f, "start", ""}, {0.5f, "middle", ""}, {1.0f, "end", ""}});
    CHECK(crossed(*clip, 0.0, 0.25, false) == names{"start:"});
    CHECK(crossed(*clip, 0.25, 0.5, false).empty());
    CHECK(crossed(*clip, 0.5, 0.75, false) == names{"middle:"});
    // A clip played once fires its end when the playhead reaches it, and then nothing more.
    CHECK(crossed(*clip, 0.75, 1.0, false) == names{"end:"});
    CHECK(crossed(*clip, 1.0, 1.0, false).empty());
    CHECK(crossed(*clip, 0.0, 2.0, false) == names{"start:", "middle:", "end:"});
}

TEST_CASE("animation events: a loop fires each event once per pass, and an event at the duration is its next start")
{
    const auto clip = make_clip("walk", 1.0f, {{0.0f, "footstep", "left"}, {0.5f, "footstep", "right"}});
    CHECK(crossed(*clip, 0.25, 2.75, true) ==
          names{"footstep:right", "footstep:left", "footstep:right", "footstep:left", "footstep:right"});
    CHECK(crossed(*clip, 0.75, 1.25, true) == names{"footstep:left"});
    CHECK(crossed(*clip, 0.75, 1.0, true).empty());

    const auto seam = make_clip("seam", 1.0f, {{0.5f, "middle", ""}, {1.0f, "seam", ""}});
    CHECK(crossed(*seam, 0.75, 1.25, true) == names{"seam:"});
    CHECK(crossed(*seam, 0.25, 0.75, true) == names{"middle:"});

    // A step spanning more passes than the cap fires the latest ones only.
    const auto tiny = make_clip("tiny", 0.01f, {{0.0f, "tick", ""}});
    CHECK(crossed(*tiny, 0.0, 10.0, true).size() == static_cast<std::size_t>(runtime::animation::max_event_passes));
}

TEST_CASE("animation events: playing backwards fires in reverse, from the top of the step")
{
    const auto clip = make_clip("walk", 1.0f, {{0.0f, "footstep", "left"}, {0.5f, "footstep", "right"}});
    CHECK(crossed(*clip, 0.5, 0.25, true) == names{"footstep:right"});
    CHECK(crossed(*clip, 1.25, 0.75, true) == names{"footstep:left"});
    CHECK(crossed(*clip, 2.25, 0.25, true) ==
          names{"footstep:left", "footstep:right", "footstep:left", "footstep:right"});
    // Played once backwards, a clip fires its start when the playhead reaches it.
    CHECK(crossed(*clip, 0.25, 0.0, false) == names{"footstep:left"});
    CHECK(crossed(*clip, 1.0, 0.75, false).empty());
}

TEST_CASE("animation events: an animator's clip layer fires once per crossing, its loop included")
{
    runtime::animator_component animator{make_skeleton(), gait_clips()};
    REQUIRE(animator.play("walk"));
    const double step = 0.25;
    animator.advance(step);
    CHECK(fired_names(animator.events()) == names{"walk:left"});
    CHECK(animator.events()[0].weight == doctest::Approx(1.0f));
    animator.advance(step);
    CHECK(animator.events().empty());
    animator.advance(step);
    CHECK(fired_names(animator.events()) == names{"walk:right"});
    animator.advance(step);
    CHECK(animator.events().empty());
    animator.advance(step);
    CHECK(fired_names(animator.events()) == names{"walk:left"});

    // A step that spans a whole cycle fires both feet.
    animator.advance(1.0);
    CHECK(fired_names(animator.events()) == names{"walk:right", "walk:left"});
}

TEST_CASE("animation events: during a cross-fade each layer fires its own crossings, by its share")
{
    runtime::animator_component animator{make_skeleton(), gait_clips()};
    REQUIRE(animator.play("walk"));
    animator.advance(0.4);
    REQUIRE(animator.play("run", 0.5f));
    animator.advance(0.125);
    // The walk crosses its right foot at 0.5, the run its left foot at its start.
    REQUIRE(fired_names(animator.events()) == names{"walk:right", "run:left"});
    CHECK(animator.events()[0].weight == doctest::Approx(0.75f));
    CHECK(animator.events()[1].weight == doctest::Approx(0.25f));
}

TEST_CASE("animation events: a blend space fires its leading child's events, once per crossing")
{
    std::string error;
    auto graph = runtime::animation::parse_animation_graph(R"({
        "parameters": [ { "name": "speed" } ],
        "layers": [ { "name": "base", "states": [ { "name": "move", "motion": { "blend_1d": "speed", "children": [
            { "motion": "walk", "position": 0 }, { "motion": "run", "position": 1 } ] } } ] } ]
    })",
                                                           &error);
    INFO(error);
    REQUIRE(graph != nullptr);
    const std::vector<std::shared_ptr<const animation_clip>> clips = gait_clips();
    runtime::animation::graph_instance instance{graph, make_skeleton(), clips};

    // Blended halfway, the cycle lasts 0.75 s: two footsteps a cycle, not one per child.
    REQUIRE(instance.set_float("speed", 0.5f));
    names heard;
    for (int step = 0; step < 44; ++step)
    {
        instance.advance(1.0f / 32.0f);
        for (const runtime::animation::fired_clip_event& fired : instance.events())
        {
            CHECK(fired.weight == doctest::Approx(1.0f));
            CHECK(fired.layer == 0);
            heard.push_back(fired.event->data);
        }
    }
    CHECK(heard == names{"left", "right", "left", "right"});

    // Past halfway the run leads.
    REQUIRE(instance.set_float("speed", 0.75f));
    names leaders;
    for (int step = 0; step < 32; ++step)
    {
        instance.advance(1.0f / 32.0f);
        for (const runtime::animation::fired_clip_event& fired : instance.events())
        {
            leaders.push_back(fired.clip->name());
        }
    }
    REQUIRE_FALSE(leaders.empty());
    for (const std::string& leader : leaders)
    {
        CHECK(leader == "run");
    }

    // A layer of weight 0 fires nothing.
    REQUIRE(instance.set_layer_weight(0, 0.0f));
    for (int step = 0; step < 32; ++step)
    {
        instance.advance(1.0f / 32.0f);
        CHECK(instance.events().empty());
    }
}

TEST_CASE("animation events: a graph's cross-fade fires both states' crossings, each by its share")
{
    std::string error;
    auto graph = runtime::animation::parse_animation_graph(R"({
        "parameters": [ { "name": "go", "type": "trigger" } ],
        "layers": [ { "name": "base",
            "states": [ { "name": "walking", "motion": "walk" }, { "name": "running", "motion": "run" } ],
            "transitions": [ { "from": "walking", "to": "running", "duration": 0.5,
                               "conditions": [ { "parameter": "go" } ] } ] } ]
    })",
                                                           &error);
    INFO(error);
    REQUIRE(graph != nullptr);
    const std::vector<std::shared_ptr<const animation_clip>> clips = gait_clips();
    runtime::animation::graph_instance instance{graph, make_skeleton(), clips};
    instance.advance(0.4f);
    CHECK(fired_names(instance.events()) == names{"walk:left"});
    REQUIRE(instance.set_trigger("go"));
    // The trigger takes the transition at the end of this step; its crossings fire on the next.
    instance.advance(0.0f);
    instance.advance(0.125f);
    REQUIRE(fired_names(instance.events()) == names{"walk:right", "run:left"});
    CHECK(instance.events()[0].weight == doctest::Approx(0.75f));
    CHECK(instance.events()[1].weight == doctest::Approx(0.25f));
}

TEST_CASE("animation events: advance_animators emits each crossing on the main thread, after the transitions")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    constexpr std::size_t count = 16;
    std::vector<runtime::node*> walkers;
    for (std::size_t i = 0; i < count; ++i)
    {
        runtime::node& walker = scene.create_node(core::string_id{"walker" + std::to_string(i)});
        runtime::animator_component* animator =
            walker.add_component(runtime::animator_component{make_skeleton(), gait_clips()});
        REQUIRE(animator != nullptr);
        REQUIRE(animator->play(i % 2 == 0 ? "walk" : "run"));
        walkers.push_back(&walker);
    }
    scenes.update();

    core::job_pool jobs;
    core::event_bus events;
    const std::thread::id main_thread = std::this_thread::get_id();
    bool all_on_main_thread = true;
    std::vector<runtime::node*> heard;
    std::vector<std::string> clips;
    auto subscription = events.subscribe<runtime::animation_clip_event>(
        [&](const runtime::animation_clip_event& event)
        {
            all_on_main_thread = all_on_main_thread && std::this_thread::get_id() == main_thread;
            heard.push_back(event.owner);
            clips.push_back(event.fired.clip->name() + ":" + event.fired.event->data);
        });

    runtime::advance_animators(scenes, &jobs, &events, 0.125);
    CHECK(all_on_main_thread);
    REQUIRE(heard.size() == count);
    for (std::size_t i = 0; i < count; ++i)
    {
        CHECK(heard[i] == walkers[i]);
        CHECK(clips[i] == (i % 2 == 0 ? "walk:left" : "run:left"));
    }

    // The next quarter of a second crosses the run's right foot at 0.25 s and nothing of the walk.
    heard.clear();
    clips.clear();
    runtime::advance_animators(scenes, nullptr, &events, 0.25);
    REQUIRE(heard.size() == count / 2);
    for (const std::string& clip : clips)
    {
        CHECK(clip == "run:right");
    }
    scenes.quit();
}
