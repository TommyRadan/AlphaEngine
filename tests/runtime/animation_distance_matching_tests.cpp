// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/distance_matching.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/skeleton.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::graph_instance;
    using runtime::animation::joint_track;
    using runtime::animation::skeleton;
    using runtime::animation::skeleton_joint;

    constexpr float step = 1.0f / 60.0f;

    std::shared_ptr<const skeleton> body()
    {
        skeleton_joint hips;
        hips.name = "hips";
        hips.bind_pose.translation = math::vec3{0.0f, 1.0f, 0.0f};
        return std::make_shared<const skeleton>(std::vector<skeleton_joint>{hips});
    }

    // A clip of @p seconds moving the hips forwards (+Z) as far as @p along says at each time, keyed 120 times a
    // second.
    template<typename Along>
    std::shared_ptr<const animation_clip> moving(const char* name, float seconds, Along along)
    {
        joint_track hips{.joint = 0};
        const int keys = static_cast<int>(std::round(seconds * 120.0f));
        for (int key = 0; key <= keys; ++key)
        {
            const float t = seconds * static_cast<float>(key) / static_cast<float>(keys);
            hips.translation.keys.push_back({.time = t, .value = math::vec3{0.0f, 1.0f, along(t)}});
        }
        return std::make_shared<const animation_clip>(name, std::vector<joint_track>{hips});
    }

    // "walk" at 1.5 m/s; "stop" slowing from it to a halt over a second, 0.75 m, then standing a fifth of one;
    // "start" speeding up from standing at 1.5 m/s/s for a second, 0.75 m.
    std::vector<std::shared_ptr<const animation_clip>> clips()
    {
        return {moving("walk", 1.0f, [](float t) { return 1.5f * t; }),
                moving("stop", 1.2f, [](float t) { return t < 1.0f ? 1.5f * t - 0.75f * t * t : 0.75f; }),
                moving("start", 1.0f, [](float t) { return 0.75f * t * t; })};
    }

    std::shared_ptr<const runtime::animation::animation_graph> graph()
    {
        std::string error;
        auto made = runtime::animation::parse_animation_graph(R"({
            "version": 1,
            "parameters": [ { "name": "remaining" }, { "name": "travelled" },
                            { "name": "stop", "type": "trigger" }, { "name": "go", "type": "trigger" } ],
            "root_motion": { "joint": "hips", "rotation": "none" },
            "layers": [ { "name": "base", "entry": "walk",
                "states": [
                    { "name": "walk", "motion": "walk" },
                    { "name": "stop", "motion": { "clip": "stop", "loop": false },
                      "distance_matching": { "parameter": "remaining", "mode": "stop" } },
                    { "name": "start", "motion": { "clip": "start", "loop": false },
                      "distance_matching": { "parameter": "travelled", "mode": "start" } } ],
                "transitions": [
                    { "from": "walk", "to": "stop", "duration": 0.2, "blend": "inertialize",
                      "conditions": [ { "parameter": "stop" } ] },
                    { "from": "stop", "to": "start", "duration": 0.2, "blend": "inertialize",
                      "conditions": [ { "parameter": "go" } ] } ] } ]
        })",
                                                              &error);
        INFO(error);
        REQUIRE(made != nullptr);
        return made;
    }
} // namespace

TEST_CASE("distance matching: a clip's distance curve is how far its root has travelled over the ground")
{
    const auto stop = clips()[1];
    const runtime::animation::distance_curve curve =
        runtime::animation::build_distance_curve(*stop, 0, math::vec3{0.0f, 1.0f, 0.0f});
    CHECK(curve.total() == doctest::Approx(0.75f).epsilon(1e-3));
    CHECK(curve.distance_at(0.5f) == doctest::Approx(0.5625f).epsilon(1e-3));
    // Half the way: 1.5 t - 0.75 t^2 = 0.375.
    CHECK(curve.time_at(0.375f) == doctest::Approx(1.0f - std::sqrt(0.5f)).epsilon(1e-3));
    // Standing at the end, the first time it got there.
    CHECK(curve.time_at(0.75f) == doctest::Approx(1.0f).epsilon(1e-2));
    CHECK(curve.time_at(5.0f) == doctest::Approx(1.2f));
    CHECK(curve.time_at(-1.0f) == doctest::Approx(0.0f));
    // A clip that does not move its root, or a joint it does not move, has no curve.
    CHECK(runtime::animation::build_distance_curve(*stop, 3, math::vec3{0.0f, 1.0f, 0.0f}).times.empty());
}

TEST_CASE("distance matching: a stop played by the distance left to its mark ends on the mark")
{
    for (const float mark : {5.0f, 3.33f, 7.91f})
    {
        CAPTURE(mark);
        graph_instance instance{graph(), body(), clips()};
        REQUIRE(instance.is_valid());
        const auto* curve = instance.distance_curve_of(instance.graph()->layers[0].states[1].motion);
        REQUIRE(curve != nullptr);
        const float stopping = curve->total();

        // Walking by root motion; once the mark is as near as the stop
        // travels, the stop plays by how far there is left to go.
        float at = 0.0f;
        bool stopped = false;
        for (int i = 0; i < 600; ++i)
        {
            const float remaining = mark - at;
            instance.set_float("remaining", remaining);
            if (!stopped && remaining <= stopping)
            {
                instance.set_trigger("stop");
                stopped = true;
            }
            instance.advance(step);
            at += instance.root_motion().translation.z;
        }
        CHECK(instance.state_name(0) == "stop");
        CHECK(at == doctest::Approx(mark).epsilon(0.002));
        CHECK(instance.status(0).normalized_time >= 0.8f);
    }
}

TEST_CASE("distance matching: a start played by the distance travelled follows the character it does not move")
{
    graph_instance instance{graph(), body(), clips()};
    REQUIRE(instance.set_float("remaining", 0.0f));
    REQUIRE(instance.set_trigger("stop"));
    instance.advance(step);
    REQUIRE(instance.state_name(0) == "stop");
    REQUIRE(instance.set_trigger("go"));
    instance.advance(step);
    REQUIRE(instance.state_name(0) == "start");
    const auto* curve = instance.distance_curve_of(instance.graph()->layers[0].states[2].motion);
    REQUIRE(curve != nullptr);

    // Gameplay moves the character, accelerating at half the clip's rate: the clip plays at half its speed.
    for (int i = 1; i <= 90; ++i)
    {
        const float t = static_cast<float>(i) * step;
        const float travelled = 0.375f * t * t;
        instance.set_float("travelled", travelled);
        instance.advance(step);
        CHECK(instance.status(0).normalized_time == doctest::Approx(curve->time_at(travelled)).epsilon(1e-4));
    }
}

TEST_CASE("distance matching: the graph reads a state's distance matching and refuses one on no clip")
{
    const auto made = graph();
    const runtime::animation::graph_state& stop = made->layers[0].states[1];
    CHECK(stop.distance_parameter == made->find_parameter("remaining"));
    CHECK(stop.distance == runtime::animation::distance_mode::stop);
    CHECK(made->layers[0].states[2].distance == runtime::animation::distance_mode::start);
    CHECK(made->layers[0].states[0].distance_parameter == runtime::animation::no_graph_index);

    std::string error;
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "parameters": [ { "name": "d" } ], "layers": [ { "name": "a", "entry": "s", "states": [
                   { "name": "s", "motion": { "blend_1d": "d", "children": [ { "motion": "x", "position": 0 } ] },
                     "distance_matching": { "parameter": "d" } } ] } ] })",
              &error) == nullptr);
    CHECK(error.find("no clip") != std::string::npos);
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "parameters": [ { "name": "d" } ], "layers": [ { "name": "a", "entry": "s", "states": [
                   { "name": "s", "motion": "x", "distance_matching": { "parameter": "d", "mode": "sideways" } } ] } ] })",
              &error) == nullptr);
    CHECK(error.find("mode") != std::string::npos);
}
