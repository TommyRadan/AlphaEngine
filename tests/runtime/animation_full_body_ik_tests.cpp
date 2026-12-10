// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <core/math/math.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/full_body_ik.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/animation/skeleton.hpp>

#if ALPHA_WITH_PHYSICS
#include <assets/ragdoll.hpp>
#endif

namespace
{
    namespace math = core::math;
    using runtime::animation::full_body_effector;
    using runtime::animation::full_body_settings;
    using runtime::animation::joint_limit;
    using runtime::animation::joint_limit_kind;
    using runtime::animation::skeleton;
    using runtime::animation::skeleton_joint;
    using runtime::animation::solve_full_body;

    enum joint_index : std::size_t
    {
        hips,
        spine,
        chest,
        upper_arm_l,
        lower_arm_l,
        hand_l,
        upper_arm_r,
        lower_arm_r,
        hand_r,
        upper_leg_l,
        lower_leg_l,
        foot_l,
        upper_leg_r,
        lower_leg_r,
        foot_r,
    };

    skeleton_joint joint(const char* name, std::size_t parent, const math::vec3& translation)
    {
        skeleton_joint out;
        out.name = name;
        out.parent = parent;
        out.bind_pose.translation = translation;
        return out;
    }

    // A figure standing on the ground, arms out to the sides (along z).
    skeleton make_figure()
    {
        return skeleton{std::vector<skeleton_joint>{
            joint("hips", runtime::animation::no_joint, {0.0f, 0.95f, 0.0f}),
            joint("spine", hips, {0.0f, 0.15f, 0.0f}),
            joint("chest", spine, {0.0f, 0.25f, 0.0f}),
            joint("upper_arm_l", chest, {0.0f, 0.1f, -0.2f}),
            joint("lower_arm_l", upper_arm_l, {0.0f, 0.0f, -0.28f}),
            joint("hand_l", lower_arm_l, {0.0f, 0.0f, -0.26f}),
            joint("upper_arm_r", chest, {0.0f, 0.1f, 0.2f}),
            joint("lower_arm_r", upper_arm_r, {0.0f, 0.0f, 0.28f}),
            joint("hand_r", lower_arm_r, {0.0f, 0.0f, 0.26f}),
            joint("upper_leg_l", hips, {0.0f, -0.05f, -0.1f}),
            joint("lower_leg_l", upper_leg_l, {0.0f, -0.42f, 0.0f}),
            joint("foot_l", lower_leg_l, {0.0f, -0.42f, 0.0f}),
            joint("upper_leg_r", hips, {0.0f, -0.05f, 0.1f}),
            joint("lower_leg_r", upper_leg_r, {0.0f, -0.42f, 0.0f}),
            joint("foot_r", lower_leg_r, {0.0f, -0.42f, 0.0f}),
        }};
    }

    std::vector<math::trs> model_of(const skeleton& figure, const std::vector<math::trs>& pose)
    {
        std::vector<math::trs> model;
        runtime::animation::model_pose(figure, pose, model);
        return model;
    }

    full_body_settings settings_for(const skeleton& figure)
    {
        full_body_settings settings;
        settings.root = hips;
        settings.iterations = 24;
        settings.stiffness.assign(figure.joint_count(), 0.0f);
        settings.stiffness[hips] = 0.3f;
        settings.stiffness[spine] = 0.4f;
        settings.stiffness[chest] = 0.4f;
        return settings;
    }

    // The feet held where they stand and the left hand reaching @p target.
    std::vector<full_body_effector> reach(const std::vector<math::trs>& model, const math::vec3& target, float weight)
    {
        return {
            full_body_effector{.joint = hand_l, .position = target, .weight = weight},
            full_body_effector{.joint = foot_l, .position = model[foot_l].translation},
            full_body_effector{.joint = foot_r, .position = model[foot_r].translation},
        };
    }
} // namespace

TEST_CASE("full-body ik: a reachable target is met while the planted feet stay put")
{
    const skeleton figure = make_figure();
    std::vector<math::trs> pose = figure.bind_pose();
    const std::vector<math::trs> before = model_of(figure, pose);
    // Low and in front: out of the arm's reach unless the body bends and the hips drop.
    const math::vec3 target{0.45f, 0.75f, -0.35f};
    REQUIRE(math::length(target - before[upper_arm_l].translation) > 0.54f);
    // A rigid spine: only the hips' drop and lean bring the shoulder near enough.
    full_body_settings settings = settings_for(figure);
    settings.stiffness[spine] = 1.0f;
    settings.stiffness[chest] = 1.0f;

    REQUIRE(solve_full_body(figure, pose, reach(before, target, 1.0f), settings));
    const std::vector<math::trs> after = model_of(figure, pose);
    CHECK(math::length(after[hand_l].translation - target) < 0.02f);
    CHECK(math::length(after[foot_l].translation - before[foot_l].translation) < 0.02f);
    CHECK(math::length(after[foot_r].translation - before[foot_r].translation) < 0.02f);
    // The pelvis moved to let the hand reach.
    CHECK(math::length(after[hips].translation - before[hips].translation) > 0.01f);
}

TEST_CASE("full-body ik: every bone keeps its length")
{
    const skeleton figure = make_figure();
    std::vector<math::trs> pose = figure.bind_pose();
    const std::vector<math::trs> before = model_of(figure, pose);
    REQUIRE(solve_full_body(figure, pose, reach(before, {0.6f, 1.6f, -0.2f}, 1.0f), settings_for(figure)));
    const std::vector<math::trs> after = model_of(figure, pose);
    for (std::size_t j = 0; j < figure.joint_count(); ++j)
    {
        const std::size_t parent = figure.joints()[j].parent;
        if (parent == runtime::animation::no_joint)
        {
            continue;
        }
        INFO("joint ", figure.joints()[j].name);
        const float was = math::length(before[j].translation - before[parent].translation);
        const float is = math::length(after[j].translation - after[parent].translation);
        CHECK(is == doctest::Approx(was).epsilon(1e-4));
    }
}

TEST_CASE("full-body ik: a weight of 0 leaves the pose as it was")
{
    const skeleton figure = make_figure();
    std::vector<math::trs> pose = figure.bind_pose();
    pose[lower_arm_l].rotation = math::normalize(math::quat{0.9f, 0.1f, 0.3f, 0.0f});
    const std::vector<math::trs> original = pose;
    const std::vector<full_body_effector> effectors{
        full_body_effector{.joint = hand_l, .position = {1.0f, 0.0f, 0.0f}, .weight = 0.0f},
        full_body_effector{.joint = foot_r, .position = {0.0f, 0.5f, 0.0f}, .weight = 0.0f},
    };
    CHECK_FALSE(solve_full_body(figure, pose, effectors, settings_for(figure)));
    REQUIRE(pose.size() == original.size());
    CHECK(std::memcmp(pose.data(), original.data(), pose.size() * sizeof(math::trs)) == 0);
}

TEST_CASE("full-body ik: the same inputs give the same pose")
{
    const skeleton figure = make_figure();
    const std::vector<math::trs> start = figure.bind_pose();
    const std::vector<math::trs> model = model_of(figure, start);
    std::vector<math::trs> first = start;
    std::vector<math::trs> second = start;
    const auto effectors = reach(model, {0.3f, 0.9f, -0.5f}, 0.7f);
    solve_full_body(figure, first, effectors, settings_for(figure));
    solve_full_body(figure, second, effectors, settings_for(figure));
    CHECK(std::memcmp(first.data(), second.data(), first.size() * sizeof(math::trs)) == 0);
}

TEST_CASE("full-body ik: a weight between 0 and 1 reaches part of the way")
{
    const skeleton figure = make_figure();
    std::vector<math::trs> pose = figure.bind_pose();
    const std::vector<math::trs> before = model_of(figure, pose);
    const math::vec3 target{0.3f, 1.2f, -0.5f};
    REQUIRE(solve_full_body(figure, pose, reach(before, target, 0.5f), settings_for(figure)));
    const std::vector<math::trs> after = model_of(figure, pose);
    const math::vec3 halfway = math::lerp(before[hand_l].translation, target, 0.5f);
    CHECK(math::length(after[hand_l].translation - halfway) < 0.03f);
}

TEST_CASE("full-body ik: an effector's offset reaches the target and its rotation turns the joint")
{
    const skeleton figure = make_figure();
    std::vector<math::trs> pose = figure.bind_pose();
    const std::vector<math::trs> before = model_of(figure, pose);
    // The forearm's far end, where the hand is, reaches.
    const math::vec3 target{0.35f, 1.3f, -0.45f};
    const math::quat turned = math::normalize(math::quat{0.8f, 0.0f, 0.6f, 0.0f});
    std::vector<full_body_effector> effectors{
        full_body_effector{.joint = lower_arm_l, .offset = {0.0f, 0.0f, -0.26f}, .position = target},
        full_body_effector{.joint = foot_l, .position = before[foot_l].translation},
        full_body_effector{
            .joint = foot_r, .position = before[foot_r].translation, .has_rotation = true, .rotation = turned},
    };
    REQUIRE(solve_full_body(figure, pose, effectors, settings_for(figure)));
    const std::vector<math::trs> after = model_of(figure, pose);
    CHECK(math::length(after[hand_l].translation - target) < 0.02f);
    CHECK(std::abs(math::dot(after[foot_r].rotation, turned)) == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("full-body ik: joint limits hold")
{
    const skeleton figure = make_figure();
    full_body_settings settings = settings_for(figure);
    settings.limits.resize(figure.joint_count());
    // The elbow a hinge about y, bending one way only and by at most 60 degrees.
    joint_limit& elbow = settings.limits[lower_arm_l];
    elbow.kind = joint_limit_kind::hinge;
    elbow.frame = math::quat_from_basis({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f});
    elbow.min_angle = 0.0f;
    elbow.max_angle = 1.0471976f;
    // The shoulder a cone of 30 degrees with no twist.
    joint_limit& shoulder = settings.limits[upper_arm_l];
    shoulder.kind = joint_limit_kind::cone;
    shoulder.frame = math::quat_from_basis({0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f});
    shoulder.swing_y = 0.5235988f;
    shoulder.swing_z = 0.5235988f;
    shoulder.min_angle = 0.0f;
    shoulder.max_angle = 0.0f;

    std::vector<math::trs> pose = figure.bind_pose();
    const std::vector<math::trs> before = model_of(figure, pose);
    // A target close to the shoulder, which the arm reaches only by folding.
    REQUIRE(solve_full_body(figure, pose, reach(before, {0.2f, 1.2f, -0.15f}, 1.0f), settings));
    for (const std::size_t j : {std::size_t{lower_arm_l}, std::size_t{upper_arm_l}})
    {
        const math::quat bind = figure.joints()[j].bind_pose.rotation;
        const math::quat held = runtime::animation::clamp_to_limit(settings.limits[j], bind, pose[j].rotation);
        CHECK(std::abs(math::dot(held, pose[j].rotation)) == doctest::Approx(1.0f).epsilon(1e-5));
    }
    // The hinge turns about its axis alone.
    const math::vec3 axis = before[lower_arm_l].rotation * math::vec3{0.0f, 1.0f, 0.0f};
    const math::vec3 still = pose[lower_arm_l].rotation * math::vec3{0.0f, 1.0f, 0.0f};
    CHECK(math::dot(axis, still) == doctest::Approx(1.0f).epsilon(1e-4));
}

TEST_CASE("full-body ik: a limit leaves a rotation within it as it is and clamps one beyond it")
{
    joint_limit hinge;
    hinge.kind = joint_limit_kind::hinge;
    hinge.min_angle = -0.5f;
    hinge.max_angle = 0.5f;
    const math::quat inside{std::cos(0.2f), std::sin(0.2f), 0.0f, 0.0f};
    const math::quat outside{std::cos(0.6f), std::sin(0.6f), 0.0f, 0.0f};
    CHECK(std::abs(math::dot(runtime::animation::clamp_to_limit(hinge, math::quat{}, inside), inside)) ==
          doctest::Approx(1.0f));
    const math::quat clamped = runtime::animation::clamp_to_limit(hinge, math::quat{}, outside);
    CHECK(clamped.x == doctest::Approx(std::sin(0.25f)).epsilon(1e-4));
}

#if ALPHA_WITH_PHYSICS
TEST_CASE("full-body ik: a ragdoll's parts give the joints their limits")
{
    const skeleton figure = make_figure();
    assets::ragdoll ragdoll;
    ragdoll.parts.push_back(assets::ragdoll_part{.joint = "hips"});
    ragdoll.parts.push_back(assets::ragdoll_part{.joint = "chest"});
    assets::ragdoll_part elbow{.joint = "lower_arm_l"};
    elbow.constraint = assets::ragdoll_constraint::hinge;
    elbow.axis = math::vec3{0.0f, 1.0f, 0.0f};
    elbow.limit_min = 0.0f;
    elbow.limit_max = 120.0f;
    ragdoll.parts.push_back(elbow);
    const auto limits = runtime::animation::joint_limits_from_ragdoll(figure, ragdoll);
    REQUIRE(limits.size() == figure.joint_count());
    CHECK(limits[hips].kind == joint_limit_kind::none);
    CHECK(limits[chest].kind == joint_limit_kind::cone);
    CHECK(limits[lower_arm_l].kind == joint_limit_kind::hinge);
    CHECK(limits[lower_arm_l].max_angle == doctest::Approx(2.0943951f));
    CHECK(limits[hand_l].kind == joint_limit_kind::none);
    // The hinge's axis is the frame's first.
    const math::vec3 axis = limits[lower_arm_l].frame * math::vec3{1.0f, 0.0f, 0.0f};
    CHECK(axis.y == doctest::Approx(1.0f));
}
#endif

namespace
{
    const char* const full_body_graph = R"({
        "version": 1,
        "ik": [
            { "name": "hand", "type": "full_body", "joint": "lower_arm_l", "offset": [0, 0, -0.26], "blend_time": 0.5 },
            { "name": "left", "type": "full_body", "joint": "foot_l" },
            { "name": "right", "type": "full_body", "joint": "foot_r" }
        ],
        "full_body": { "root": "hips", "iterations": 24, "stiffness": { "hips": 0.3, "spine": 0.4, "chest": 0.4 } },
        "layers": [ { "name": "base", "states": [ { "name": "stand", "motion": "stand" } ] } ]
    })";

    std::shared_ptr<const runtime::animation::animation_graph> parse_graph(const char* text)
    {
        std::string error;
        auto graph = runtime::animation::parse_animation_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }
} // namespace

TEST_CASE("full-body ik: the graph reads full-body effectors and their settings")
{
    const auto graph = parse_graph(full_body_graph);
    REQUIRE(graph->ik.size() == 3);
    CHECK(graph->ik[0].kind == runtime::animation::ik_kind::full_body);
    CHECK(graph->ik[0].offset.z == doctest::Approx(-0.26f));
    CHECK(graph->ik[0].blend_time == doctest::Approx(0.5f));
    CHECK(graph->full_body.root == "hips");
    CHECK(graph->full_body.iterations == 24);
    REQUIRE(graph->full_body.stiffness.size() == 3);

    std::string error;
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "ik": [ { "name": "a", "type": "two_bone", "joint": "foot_l", "offset": [0, 0, 1] } ],
                   "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "s" } ] } ] })",
              &error) == nullptr);
    CHECK(error.find("offset") != std::string::npos);
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "full_body": { "stiffness": { "hips": 2 } },
                   "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "s" } ] } ] })",
              &error) == nullptr);
}

TEST_CASE("full-body ik: the graph solves its effectors together, easing a weight in over its blend time")
{
    const auto figure = std::make_shared<const skeleton>(make_figure());
    runtime::animation::graph_instance instance{parse_graph(full_body_graph), figure, {}};
    std::vector<math::trs> pose;
    instance.evaluate(pose);
    const std::vector<math::trs> before = model_of(*figure, pose);
    const math::vec3 target{0.45f, 0.8f, -0.35f};

    instance.set_ik_target(instance.find_ik("hand"), target, 1.0f);
    instance.set_ik_target(instance.find_ik("left"), before[foot_l].translation, 1.0f);
    instance.set_ik_target(instance.find_ik("right"), before[foot_r].translation, 1.0f);
    // The hand eases in over half a second.
    instance.advance(0.25f);
    CHECK(instance.ik_weight(instance.find_ik("hand")) == doctest::Approx(0.5f));
    CHECK(instance.ik_weight(instance.find_ik("left")) == doctest::Approx(1.0f));
    instance.advance(0.25f);
    instance.evaluate(pose);
    const std::vector<math::trs> after = model_of(*figure, pose);
    CHECK(math::length(after[hand_l].translation - target) < 0.02f);
    CHECK(math::length(after[foot_l].translation - before[foot_l].translation) < 0.02f);
    CHECK(math::length(after[foot_r].translation - before[foot_r].translation) < 0.02f);

    // Eased out, it lets go of its target and the pose goes back.
    instance.set_ik_target(instance.find_ik("hand"), math::vec3{0.0f, 0.0f, 0.0f}, 0.0f);
    instance.advance(0.25f);
    instance.evaluate(pose);
    const std::vector<math::trs> halfway = model_of(*figure, pose);
    CHECK(math::length(halfway[hand_l].translation - math::vec3{0.0f, 0.0f, 0.0f}) > 0.5f);
    instance.set_ik_target(instance.find_ik("left"), math::vec3{0.0f, 0.0f, 0.0f}, 0.0f);
    instance.set_ik_target(instance.find_ik("right"), math::vec3{0.0f, 0.0f, 0.0f}, 0.0f);
    instance.advance(0.25f);
    instance.evaluate(pose);
    const std::vector<math::trs> released = model_of(*figure, pose);
    CHECK(math::length(released[hand_l].translation - before[hand_l].translation) < 1e-4f);
}
