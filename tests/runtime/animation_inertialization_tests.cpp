// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/math/curve.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/inertialization.hpp>
#include <runtime/animation/skeleton.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::animation_graph;
    using runtime::animation::graph_instance;
    using runtime::animation::inertial_offset;
    using runtime::animation::joint_track;
    using runtime::animation::transition_blend;

    using clip_list = std::vector<std::shared_ptr<const animation_clip>>;

    constexpr float step = 1.0f / 60.0f;

    std::shared_ptr<const runtime::animation::skeleton> make_skeleton()
    {
        return std::make_shared<const runtime::animation::skeleton>(std::vector<runtime::animation::skeleton_joint>{
            {.name = "root"},
            {.name = "arm", .parent = 0},
        });
    }

    // A clip moving joint 0 along x from @p from to @p to over 2 seconds,
    // and giving joint 1's one morph target @p weight.
    std::shared_ptr<const animation_clip> slide(const std::string& name, float from, float to, float weight = 0.0f)
    {
        joint_track root;
        root.joint = 0;
        root.translation.keys = {{.time = 0.0f, .value = math::vec3{from, 0.0f, 0.0f}},
                                 {.time = 2.0f, .value = math::vec3{to, 0.0f, 0.0f}}};
        joint_track arm;
        arm.joint = 1;
        math::curve<float> curve;
        curve.keys = {{.time = 0.0f, .value = weight}, {.time = 2.0f, .value = weight}};
        arm.weights.push_back(std::move(curve));
        return std::make_shared<const animation_clip>(name, std::vector<joint_track>{std::move(root), std::move(arm)});
    }

    std::shared_ptr<const animation_graph> parse(const std::string& text)
    {
        std::string error;
        std::shared_ptr<const animation_graph> graph = runtime::animation::parse_animation_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }

    // "walk" slides joint 0 forwards at 1 m/s, "back" holds it at 0.4 and
    // "away" slides it backwards; "go" and "turn" take inertialized
    // transitions of @p duration seconds into them.
    std::string graph_text(float duration, const std::string& blend = "inertialize")
    {
        const std::string tail = R"(", "duration": )" + std::to_string(duration);
        return R"({
            "version": 1,
            "parameters": [ { "name": "go", "type": "trigger" }, { "name": "turn", "type": "trigger" } ],
            "layers": [ { "name": "base", "entry": "walk",
              "states": [ { "name": "walk", "motion": "walk" }, { "name": "back", "motion": "back" },
                          { "name": "away", "motion": "away" } ],
              "transitions": [
                { "from": "walk", "to": "back", "conditions": [ { "parameter": "go" } ], "blend": ")" +
               blend + tail + R"( },
                { "from": "back", "to": "away", "conditions": [ { "parameter": "turn" } ], "blend": ")" +
               blend + tail + R"( } ] } ]
        })";
    }

    clip_list clips()
    {
        return {slide("walk", 0.0f, 2.0f, 1.0f), slide("back", 0.4f, 0.4f, 0.0f), slide("away", 0.0f, -2.0f, 0.5f)};
    }

    struct sample
    {
        float x{0.0f};
        float weight{0.0f};
    };

    sample advance(graph_instance& instance, float dt = step)
    {
        instance.advance(dt);
        std::vector<math::trs> pose;
        instance.evaluate(pose);
        std::vector<float> weights;
        const std::vector<float> rest{0.0f};
        instance.evaluate_weights(1, rest, weights);
        REQUIRE(pose.size() == 2);
        REQUIRE(weights.size() == 1);
        return sample{pose[0].translation.x, weights[0]};
    }
} // namespace

TEST_CASE("inertialization: the decay starts at the offset and its velocity and ends at zero")
{
    const float x0 = 0.8f;
    const float v0 = 1.5f;
    const float duration = 0.5f;
    CHECK(inertial_offset(x0, v0, duration, 0.0f) == doctest::Approx(x0));
    const float h = 1e-3f;
    CHECK((inertial_offset(x0, v0, duration, h) - x0) / h == doctest::Approx(v0).epsilon(0.02));
    CHECK(inertial_offset(x0, v0, duration, duration) == 0.0f);
    CHECK(inertial_offset(x0, v0, duration, duration + 1.0f) == 0.0f);
    // Value, velocity and acceleration all reach zero at the end.
    const float near = duration - h;
    CHECK(std::abs(inertial_offset(x0, v0, duration, near)) < 1e-6f);
    CHECK(std::abs(inertial_offset(x0, v0, duration, near - h) - inertial_offset(x0, v0, duration, near)) < 1e-6f);
    // Heading towards zero fast enough to overshoot, it stops at zero instead.
    for (int i = 0; i < 50; ++i)
    {
        CHECK(inertial_offset(x0, -20.0f, duration, static_cast<float>(i) * 0.01f) >= -1e-6f);
    }
    CHECK(inertial_offset(x0, v0, 0.0f, 0.0f) == 0.0f);
}

TEST_CASE("inertialization: a rotation vector and the rotation it turns by are each other's inverse")
{
    const math::vec3 turn{0.3f, -1.2f, 0.5f};
    const math::vec3 back = runtime::animation::rotation_vector(runtime::animation::rotation_from_vector(turn));
    CHECK(back.x == doctest::Approx(turn.x));
    CHECK(back.y == doctest::Approx(turn.y));
    CHECK(back.z == doctest::Approx(turn.z));
}

TEST_CASE("inertialization: the blend reads from the graph and defaults to a cross-fade")
{
    const auto inertialized = parse(graph_text(0.5f));
    CHECK(inertialized->layers[0].transitions[0].blend == transition_blend::inertialize);
    const auto faded = parse(graph_text(0.5f, "cross_fade"));
    CHECK(faded->layers[0].transitions[0].blend == transition_blend::cross_fade);
    std::string error;
    CHECK(runtime::animation::parse_animation_graph(graph_text(0.5f, "pop"), &error) == nullptr);
    CHECK(error.find("blend") != std::string::npos);
}

TEST_CASE("inertialization: pose and velocity are continuous across the transition and the offset ends at its "
          "duration")
{
    const float duration = 0.5f;
    graph_instance instance{parse(graph_text(duration)), make_skeleton(), clips()};
    std::vector<sample> samples;
    for (int i = 0; i < 30; ++i)
    {
        samples.push_back(advance(instance));
    }
    instance.set_trigger("go");
    const std::size_t switched = samples.size();
    for (int i = 0; i < 60; ++i)
    {
        samples.push_back(advance(instance));
    }
    CHECK(instance.state_name(0) == "back");

    // Walking at 1 m/s, so 1/60 m a step, then easing into the hold.
    const float walk_step = step;
    for (std::size_t i = 1; i < samples.size(); ++i)
    {
        INFO("step ", i);
        CHECK(std::abs(samples[i].x - samples[i - 1].x) <= walk_step * 1.05f);
        if (i >= 2)
        {
            // The velocity changes only gradually: no corner in the path.
            const float acceleration = samples[i].x - 2.0f * samples[i - 1].x + samples[i - 2].x;
            CHECK(std::abs(acceleration) <= walk_step * 0.2f);
        }
    }
    // The step the transition was taken on carries the walk on.
    CHECK(samples[switched].x - samples[switched - 1].x == doctest::Approx(walk_step).epsilon(0.05));
    // At the duration the offset is gone: only the entered state shows.
    const std::size_t done = switched + static_cast<std::size_t>(std::ceil(duration / step));
    for (std::size_t i = done; i < samples.size(); ++i)
    {
        CHECK(samples[i].x == doctest::Approx(0.4f));
        CHECK(samples[i].weight == doctest::Approx(0.0f));
    }
    CHECK_FALSE(instance.is_inertializing());
    // The weights decay continuously from the walk's 1 as well.
    CHECK(samples[switched].weight == doctest::Approx(1.0f));
    CHECK(samples[switched + 15].weight > 0.0f);
    CHECK(samples[switched + 15].weight < 1.0f);
}

TEST_CASE("inertialization: a transition interrupting another stays continuous")
{
    graph_instance instance{parse(graph_text(0.5f)), make_skeleton(), clips()};
    std::vector<sample> samples;
    for (int i = 0; i < 20; ++i)
    {
        samples.push_back(advance(instance));
    }
    instance.set_trigger("go");
    for (int i = 0; i < 10; ++i)
    {
        samples.push_back(advance(instance));
    }
    REQUIRE(instance.is_inertializing());
    instance.set_trigger("turn");
    for (int i = 0; i < 60; ++i)
    {
        samples.push_back(advance(instance));
    }
    CHECK(instance.state_name(0) == "away");
    // No jump and no corner: the velocity changes by a bounded step each
    // step, the interruption's included, however fast the decay moves.
    for (std::size_t i = 2; i < samples.size(); ++i)
    {
        INFO("step ", i);
        CHECK(std::abs(samples[i].x - samples[i - 1].x) <= 0.06f);
        const float acceleration = samples[i].x - 2.0f * samples[i - 1].x + samples[i - 2].x;
        CHECK(std::abs(acceleration) <= 0.005f);
    }
    CHECK(advance(instance).x == doctest::Approx(-1.0f / 60.0f * 61.0f).epsilon(0.05));
}

TEST_CASE("inertialization: a duration of 0 snaps")
{
    graph_instance instance{parse(graph_text(0.0f)), make_skeleton(), clips()};
    for (int i = 0; i < 30; ++i)
    {
        advance(instance);
    }
    instance.set_trigger("go");
    const sample after = advance(instance);
    CHECK(after.x == doctest::Approx(0.4f));
    CHECK(after.weight == doctest::Approx(0.0f));
    CHECK_FALSE(instance.is_inertializing());
}

TEST_CASE("inertialization: set_state and inertialize decay the same way, by the time each step covers")
{
    graph_instance stepped{parse(graph_text(0.5f)), make_skeleton(), clips()};
    graph_instance coarse{parse(graph_text(0.5f)), make_skeleton(), clips()};
    for (int i = 0; i < 32; ++i)
    {
        advance(stepped);
    }
    for (int i = 0; i < 4; ++i)
    {
        advance(coarse, step * 8.0f);
    }
    // Entered directly, and with the pose replaced by code.
    stepped.set_state(0, 1, 0.5f, transition_blend::inertialize);
    coarse.set_state(0, 1);
    coarse.inertialize(0.5f);

    sample fine{};
    for (int i = 0; i < 8; ++i)
    {
        fine = advance(stepped);
    }
    const sample rough = advance(coarse, step * 8.0f);
    CHECK(fine.x > 0.4f);
    CHECK(rough.x > 0.4f);
    // Both decay by the time that passed, however it was stepped.
    CHECK(rough.x == doctest::Approx(fine.x).epsilon(0.1));
    for (int i = 0; i < 4; ++i)
    {
        advance(coarse, step * 8.0f);
    }
    CHECK(advance(coarse, step * 8.0f).x == doctest::Approx(0.4f));
}

TEST_CASE("inertialization: a cross-fade still evaluates both states for its duration")
{
    graph_instance instance{parse(graph_text(0.5f, "cross_fade")), make_skeleton(), clips()};
    for (int i = 0; i < 30; ++i)
    {
        advance(instance);
    }
    instance.set_trigger("go");
    advance(instance);
    CHECK(instance.status(0).previous_state == 0);
    CHECK_FALSE(instance.is_inertializing());
}
