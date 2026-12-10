// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/animation/warping.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::graph_instance;
    using runtime::animation::joint_track;
    using runtime::animation::skeleton;
    using runtime::animation::skeleton_joint;

    constexpr float pi = 3.14159265f;
    constexpr float step = 1.0f / 60.0f;

    enum joint : std::size_t
    {
        hips,
        spine,
        head,
        thigh_l,
        shin_l,
        foot_l,
        thigh_r,
        shin_r,
        foot_r,
    };

    // A figure facing glTF's +Z, its left on +X: the hips a metre up, a spine
    // and head above them and two legs of two 0.45 m bones under them.
    std::shared_ptr<const skeleton> figure()
    {
        const auto at = [](const char* name, std::size_t parent, const math::vec3& translation)
        {
            skeleton_joint made;
            made.name = name;
            made.parent = parent;
            made.bind_pose.translation = translation;
            return made;
        };
        const std::size_t none = runtime::animation::no_joint;
        return std::make_shared<const skeleton>(std::vector<skeleton_joint>{
            at("hips", none, {0.0f, 1.0f, 0.0f}),
            at("spine", hips, {0.0f, 0.2f, 0.0f}),
            at("head", spine, {0.0f, 0.4f, 0.0f}),
            at("thigh.L", hips, {0.1f, -0.05f, 0.0f}),
            at("shin.L", thigh_l, {0.0f, -0.45f, 0.0f}),
            at("foot.L", shin_l, {0.0f, -0.45f, 0.0f}),
            at("thigh.R", hips, {-0.1f, -0.05f, 0.0f}),
            at("shin.R", thigh_r, {0.0f, -0.45f, 0.0f}),
            at("foot.R", shin_r, {0.0f, -0.45f, 0.0f}),
        });
    }

    // How far a foot stands ahead of the hips at a phase of the one-second
    // stride: still on the ground for its first half while the hips pass
    // over it, then swung half a metre ahead of them, lifted.
    std::pair<float, float> stride(float phase)
    {
        phase -= std::floor(phase);
        if (phase < 0.5f)
        {
            return {0.25f - phase, 0.0f};
        }
        return {phase - 0.75f, 0.1f * std::sin((phase - 0.5f) * 2.0f * pi)};
    }

    // "walk": two strides carrying the hips forwards at 1 m/s, each leg
    // placed on its foot by the two-bone solver, keyed 60 times a second.
    std::shared_ptr<const animation_clip> walk(const skeleton& figure)
    {
        joint_track root{.joint = hips};
        std::vector<joint_track> legs{joint_track{.joint = thigh_l},
                                      joint_track{.joint = shin_l},
                                      joint_track{.joint = thigh_r},
                                      joint_track{.joint = shin_r}};
        for (int key = 0; key <= 120; ++key)
        {
            const float t = static_cast<float>(key) * step;
            std::vector<math::trs> pose = figure.bind_pose();
            pose[hips].translation = math::vec3{0.0f, 1.0f, t};
            for (const auto& [foot, side, phase] : {std::tuple{foot_l, 0.1f, t}, std::tuple{foot_r, -0.1f, t + 0.5f}})
            {
                const auto [ahead, lift] = stride(phase);
                const math::vec3 target{side, 0.1f + lift, t + ahead};
                const math::vec3 bend{0.0f, 0.0f, 1.0f};
                REQUIRE(runtime::animation::solve_two_bone(figure, pose, foot, target, &bend, 1.0f));
            }
            root.translation.keys.push_back({.time = t, .value = pose[hips].translation});
            const std::size_t joints[] = {thigh_l, shin_l, thigh_r, shin_r};
            for (std::size_t i = 0; i < 4; ++i)
            {
                legs[i].rotation.keys.push_back({.time = t, .value = pose[joints[i]].rotation});
            }
        }
        legs.insert(legs.begin(), std::move(root));
        return std::make_shared<const animation_clip>("walk", std::move(legs));
    }

    std::shared_ptr<const runtime::animation::animation_graph> warped_graph()
    {
        std::string error;
        auto graph = runtime::animation::parse_animation_graph(R"({
            "version": 1,
            "parameters": [ { "name": "speed", "default": 1 }, { "name": "direction" } ],
            "root_motion": { "joint": "hips", "rotation": "none" },
            "warping": { "speed": "speed", "direction": "direction", "pelvis": "hips",
                         "feet": ["foot.L", "foot.R"], "spine": ["spine"], "max_angle": 60 },
            "layers": [ { "name": "base", "entry": "walk", "states": [ { "name": "walk", "motion": "walk" } ] } ]
        })",
                                                               &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }

    math::vec3 position(const std::vector<math::trs>& model, std::size_t joint)
    {
        return model[joint].translation;
    }
} // namespace

TEST_CASE("warping: the stride's scale is the speed over the animated speed, within its limits, and 1 standing")
{
    CHECK(runtime::animation::stride_scale(1.5f, 1.0f, 0.5f, 2.0f) == doctest::Approx(1.5f));
    CHECK(runtime::animation::stride_scale(5.0f, 1.0f, 0.5f, 2.0f) == doctest::Approx(2.0f));
    CHECK(runtime::animation::stride_scale(0.1f, 1.0f, 0.5f, 2.0f) == doctest::Approx(0.5f));
    CHECK(runtime::animation::stride_scale(0.0f, 1.0f, 0.5f, 2.0f) == doctest::Approx(1.0f));
    CHECK(runtime::animation::stride_scale(1.0f, 0.0f, 0.5f, 2.0f) == doctest::Approx(1.0f));
}

TEST_CASE("warping: a warped stride's planted foot stays put while the root moves at the new speed")
{
    const auto body = figure();
    const std::vector<std::shared_ptr<const animation_clip>> clips{walk(*body)};
    graph_instance instance{warped_graph(), body, clips};
    REQUIRE(instance.is_valid());
    REQUIRE(instance.set_float("speed", 1.5f));

    std::vector<math::trs> pose;
    std::vector<math::trs> model;
    math::vec3 at{0.0f, 0.0f, 0.0f};
    float lowest_hips = 1.0f;
    // Each stance: where the foot first stood, and how far it strayed from there.
    struct stance
    {
        bool on{false};
        math::vec3 start{0.0f, 0.0f, 0.0f};
        float strayed{0.0f};
        int count{0};
    };
    stance stances[2];
    float worst = 0.0f;
    int judged = 0;
    for (int i = 1; i <= 240; ++i)
    {
        instance.advance(step);
        at += instance.root_motion().translation;
        instance.evaluate(pose);
        runtime::animation::model_pose(*body, pose, model);
        lowest_hips = std::min(lowest_hips, position(model, hips).y);
        const float time = static_cast<float>(i) * step;
        for (int side = 0; side < 2; ++side)
        {
            // The clip plants each foot for the first half of its stride.
            const float phase = time + (side == 1 ? 0.5f : 0.0f);
            const float within = phase - std::floor(phase);
            const bool planted = within > 0.05f && within < 0.45f;
            const math::vec3 foot = at + position(model, side == 0 ? foot_l : foot_r);
            stance& now = stances[side];
            if (planted && !now.on)
            {
                now = stance{true, foot, 0.0f, now.count};
            }
            else if (planted)
            {
                now.strayed = std::max(now.strayed, math::length(foot - now.start));
            }
            else if (now.on)
            {
                now.on = false;
                ++now.count;
                // The first stance starts before the warp has a measured speed.
                if (now.count > 1)
                {
                    worst = std::max(worst, now.strayed);
                    ++judged;
                }
            }
        }
    }
    CHECK(instance.stride_scale() == doctest::Approx(1.5f).epsilon(1e-3));
    // Four seconds at 1.5 m/s.
    CHECK(at.z == doctest::Approx(6.0f).epsilon(0.01));
    CHECK(judged >= 4);
    CHECK(worst < 0.01f);
    // The stride half again as long needs the hips lowered to reach.
    CHECK(lowest_hips < 0.995f);
}

TEST_CASE("warping: orientation warping turns the feet by the asked angle and leaves the head's facing")
{
    const auto body = figure();
    const std::vector<std::shared_ptr<const animation_clip>> clips{walk(*body)};
    graph_instance straight{warped_graph(), body, clips};
    graph_instance turned{warped_graph(), body, clips};
    REQUIRE(turned.set_float("direction", 30.0f));

    std::vector<math::trs> pose;
    std::vector<math::trs> warped;
    for (int i = 0; i < 20; ++i)
    {
        straight.advance(step);
        turned.advance(step);
    }
    straight.evaluate(pose);
    turned.evaluate(warped);
    CHECK(turned.orientation_angle() == doctest::Approx(30.0f * pi / 180.0f));
    std::vector<math::trs> model;
    std::vector<math::trs> warped_model;
    runtime::animation::model_pose(*body, pose, model);
    runtime::animation::model_pose(*body, warped, warped_model);

    // Each foot's offset from the hips, over the ground, turned 30 degrees to the left.
    for (const std::size_t foot : {foot_l, foot_r})
    {
        const math::vec3 from = position(model, foot) - position(model, hips);
        const math::vec3 to = position(warped_model, foot) - position(warped_model, hips);
        const float angle = std::atan2(to.x, to.z) - std::atan2(from.x, from.z);
        CHECK(std::remainder(angle, 2.0f * pi) == doctest::Approx(30.0f * pi / 180.0f).epsilon(0.01));
    }
    // The head faces as it did.
    const math::vec3 facing = warped_model[head].rotation * math::vec3{0.0f, 0.0f, 1.0f};
    const math::vec3 facing_before = model[head].rotation * math::vec3{0.0f, 0.0f, 1.0f};
    CHECK(math::dot(facing, facing_before) == doctest::Approx(1.0f).epsilon(1e-4));
    // The root moves the way the legs now walk.
    const math::vec3 moved = turned.root_motion().translation;
    CHECK(std::atan2(moved.x, moved.z) == doctest::Approx(30.0f * pi / 180.0f).epsilon(0.01));
}

TEST_CASE("warping: the graph reads its warping and refuses one that names no parameter")
{
    const auto graph = warped_graph();
    CHECK(graph->warping.speed_parameter == graph->find_parameter("speed"));
    CHECK(graph->warping.direction_parameter == graph->find_parameter("direction"));
    CHECK(graph->warping.feet == std::vector<std::string>{"foot.L", "foot.R"});
    CHECK(graph->warping.max_angle == doctest::Approx(60.0f * pi / 180.0f));

    std::string error;
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "warping": { "pelvis": "hips" },
                   "layers": [ { "name": "a", "entry": "s", "states": [ { "name": "s", "motion": "x" } ] } ] })",
              &error) == nullptr);
    CHECK(error.find("warping") != std::string::npos);
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "warping": { "speed": "missing" },
                   "layers": [ { "name": "a", "entry": "s", "states": [ { "name": "s", "motion": "x" } ] } ] })",
              &error) == nullptr);
}
