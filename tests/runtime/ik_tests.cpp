// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::graph_instance;
    using runtime::animation::skeleton;
    using runtime::animation::skeleton_joint;

    constexpr std::size_t pelvis = 0;
    constexpr std::size_t thigh = 1;
    constexpr std::size_t knee = 2;
    constexpr std::size_t foot = 3;

    // A straight leg hanging from a pelvis 1 above the floor (glTF +Y up):
    // thigh at the pelvis, knee 0.5 below, foot on the floor.
    std::shared_ptr<const skeleton> make_leg()
    {
        skeleton_joint root{.name = "pelvis"};
        root.bind_pose.translation = math::vec3{0.0f, 1.0f, 0.0f};
        skeleton_joint upper{.name = "thigh", .parent = pelvis};
        skeleton_joint middle{.name = "knee", .parent = thigh};
        middle.bind_pose.translation = math::vec3{0.0f, -0.5f, 0.0f};
        skeleton_joint tip{.name = "foot", .parent = knee};
        tip.bind_pose.translation = math::vec3{0.0f, -0.5f, 0.0f};
        return std::make_shared<const skeleton>(std::vector<skeleton_joint>{root, upper, middle, tip});
    }

    // A chain of four joints a metre apart up +Y from the origin.
    std::shared_ptr<const skeleton> make_chain()
    {
        std::vector<skeleton_joint> joints;
        for (std::size_t i = 0; i < 4; ++i)
        {
            skeleton_joint joint{.name = "link" + std::to_string(i)};
            if (i > 0)
            {
                joint.parent = i - 1;
                joint.bind_pose.translation = math::vec3{0.0f, 1.0f, 0.0f};
            }
            joints.push_back(joint);
        }
        return std::make_shared<const skeleton>(std::move(joints));
    }

    std::vector<math::trs> bind_pose(const skeleton& rig)
    {
        return rig.bind_pose();
    }

    math::vec3 position(const skeleton& rig, const std::vector<math::trs>& pose, std::size_t joint)
    {
        std::vector<math::trs> model;
        runtime::animation::model_pose(rig, pose, model);
        return model[joint].translation;
    }

    void check_vec(const math::vec3& actual, const math::vec3& expected, double epsilon = 1e-3)
    {
        CHECK(actual.x == doctest::Approx(expected.x).epsilon(epsilon));
        CHECK(actual.y == doctest::Approx(expected.y).epsilon(epsilon));
        CHECK(actual.z == doctest::Approx(expected.z).epsilon(epsilon));
    }

    std::shared_ptr<const runtime::animation::animation_graph> parse(const std::string& text)
    {
        std::string error;
        auto graph = runtime::animation::parse_animation_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }

    // A leg graph that holds the bind pose, with a two-bone solver on the foot
    // (on the ground when @p ground) and the pelvis as foot placement's.
    std::shared_ptr<const runtime::animation::animation_graph> leg_graph(bool ground)
    {
        return parse(std::string{R"({
            "layers": [ { "name": "base", "states": [ { "name": "stand", "motion": "stand" } ] } ],
            "ik": [ { "name": "foot", "type": "two_bone", "joint": "foot", "bend": [ 0, 0, 1 ])"} +
                     (ground ? R"(, "ground": { "ray_up": 0.5, "ray_down": 0.5 })" : "") + R"( } ],
            "foot_placement": { "pelvis": "pelvis", "max_drop": 0.3, "speed": 100000 }
        })");
    }

    std::vector<std::shared_ptr<const animation_clip>> stand()
    {
        return {std::make_shared<const animation_clip>("stand", std::vector<runtime::animation::joint_track>{})};
    }
} // namespace

TEST_CASE("ik: the shortest turn between two directions, and a pose composed into model space")
{
    const math::quat turn =
        runtime::animation::rotation_between(math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f});
    check_vec(turn * math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f});
    const math::quat back =
        runtime::animation::rotation_between(math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{-2.0f, 0.0f, 0.0f});
    check_vec(back * math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{-1.0f, 0.0f, 0.0f});
    CHECK(runtime::animation::rotation_between(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}).w == 1.0f);

    const auto rig = make_leg();
    const std::vector<math::trs> pose = bind_pose(*rig);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.0f, 0.0f});
    check_vec(position(*rig, pose, knee), math::vec3{0.0f, 0.5f, 0.0f});
}

TEST_CASE("ik: a two-bone chain reaches its target, bends the way it is told, and stretches towards one out of reach")
{
    const auto rig = make_leg();
    std::vector<math::trs> pose = bind_pose(*rig);
    const math::vec3 target{0.0f, 0.3f, 0.2f};
    const math::vec3 bend{0.0f, 0.0f, 1.0f};
    REQUIRE(runtime::animation::solve_two_bone(*rig, pose, foot, target, &bend, 1.0f));
    check_vec(position(*rig, pose, foot), target);
    CHECK(position(*rig, pose, knee).z > 0.2f);
    // The bones keep their lengths.
    CHECK(math::length(position(*rig, pose, knee) - position(*rig, pose, thigh)) == doctest::Approx(0.5f));

    std::vector<math::trs> far = bind_pose(*rig);
    REQUIRE(runtime::animation::solve_two_bone(*rig, far, foot, math::vec3{2.0f, 1.0f, 0.0f}, nullptr, 1.0f));
    check_vec(position(*rig, far, foot), math::vec3{1.0f, 1.0f, 0.0f}, 1e-2);

    std::vector<math::trs> half = bind_pose(*rig);
    REQUIRE(runtime::animation::solve_two_bone(*rig, half, foot, target, &bend, 0.5f));
    const math::vec3 between = position(*rig, half, foot);
    CHECK(math::length(between - target) > 1e-3f);
    CHECK(math::length(between) > 1e-3f);

    CHECK_FALSE(runtime::animation::solve_two_bone(*rig, pose, thigh, target, nullptr, 1.0f));
}

TEST_CASE("ik: look-at turns a joint's forward axis at the target, as far as its limit")
{
    const auto rig = make_chain();
    std::vector<math::trs> pose = bind_pose(*rig);
    const math::vec3 forward{0.0f, 0.0f, 1.0f};
    REQUIRE(runtime::animation::solve_look_at(*rig, pose, 1, math::vec3{5.0f, 1.0f, 0.0f}, forward, 3.0f, 1.0f));
    check_vec(pose[1].rotation * forward, math::vec3{1.0f, 0.0f, 0.0f});

    std::vector<math::trs> limited = bind_pose(*rig);
    const float limit = core::math::half_pi * 0.5f;
    REQUIRE(runtime::animation::solve_look_at(*rig, limited, 1, math::vec3{5.0f, 1.0f, 0.0f}, forward, limit, 1.0f));
    const math::vec3 facing = limited[1].rotation * forward;
    CHECK(std::acos(std::clamp(facing.z, -1.0f, 1.0f)) == doctest::Approx(limit).epsilon(1e-3));
}

TEST_CASE("ik: a FABRIK chain reaches a target in reach, and points straight at one beyond it")
{
    const auto rig = make_chain();
    std::vector<math::trs> pose = bind_pose(*rig);
    const math::vec3 target{1.5f, 1.5f, 0.0f};
    REQUIRE(runtime::animation::solve_fabrik(*rig, pose, 0, 3, target, 20, 1e-4f, 1.0f));
    check_vec(position(*rig, pose, 3), target, 1e-2);
    CHECK(math::length(position(*rig, pose, 2) - position(*rig, pose, 1)) == doctest::Approx(1.0f));

    std::vector<math::trs> far = bind_pose(*rig);
    REQUIRE(runtime::animation::solve_fabrik(*rig, far, 0, 3, math::vec3{0.0f, 0.0f, 5.0f}, 20, 1e-4f, 1.0f));
    check_vec(position(*rig, far, 3), math::vec3{0.0f, 0.0f, 3.0f}, 1e-2);

    CHECK_FALSE(runtime::animation::solve_fabrik(*rig, pose, 3, 0, target, 10, 1e-3f, 1.0f));
}

TEST_CASE("ik: a graph runs its solvers on the pose towards the targets it is given, after the pelvis moves")
{
    graph_instance instance{leg_graph(false), make_leg(), stand()};
    REQUIRE(instance.ik_count() == 1);
    const std::size_t solver = instance.find_ik("foot");
    REQUIRE(solver == 0);
    CHECK(instance.ik_joint(solver) == foot);

    std::vector<math::trs> pose;
    instance.evaluate(pose);
    REQUIRE(instance.ik_source(solver) != nullptr);
    check_vec(instance.ik_source(solver)->translation, math::vec3{0.0f, 0.0f, 0.0f});

    REQUIRE(instance.set_ik_target(solver, math::vec3{0.0f, 0.3f, 0.2f}));
    instance.set_pelvis_offset(math::vec3{0.0f, -0.1f, 0.0f});
    instance.evaluate(pose);
    const auto rig = make_leg();
    check_vec(position(*rig, pose, pelvis), math::vec3{0.0f, 0.9f, 0.0f});
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.3f, 0.2f});
    // The source is where the foot stood before the pelvis or the IK moved it.
    check_vec(instance.ik_source(solver)->translation, math::vec3{0.0f, 0.0f, 0.0f});

    instance.set_ik_target(solver, math::vec3{0.0f, 0.3f, 0.2f}, 0.0f);
    instance.set_pelvis_offset(math::vec3{0.0f, 0.0f, 0.0f});
    instance.evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.0f, 0.0f});
    CHECK_FALSE(instance.set_ik_target(4, math::vec3{0.0f, 0.0f, 0.0f}));
}

TEST_CASE("ik: the solvers and foot placement read from the data form, and a malformed one is refused")
{
    const auto graph = parse(R"({
        "layers": [ { "name": "base", "states": [ { "name": "stand", "motion": "stand" } ] } ],
        "ik": [ { "name": "look", "type": "look_at", "joint": "head", "forward": [ 0, 0, 2 ], "max_angle": 90 },
                { "name": "tail", "type": "fabrik", "root": "tail0", "joint": "tail3", "iterations": 5, "tolerance": 0.01 },
                { "name": "foot_l", "type": "two_bone", "joint": "foot_l",
                  "ground": { "ray_up": 0.4, "ray_down": 0.6, "align": false, "layer_mask": 3 } } ],
        "foot_placement": { "pelvis": "hips", "max_drop": 0.25, "speed": 8, "up": [ 0, 0, 1 ] }
    })");
    REQUIRE(graph->ik.size() == 3);
    CHECK(graph->ik[0].kind == runtime::animation::ik_kind::look_at);
    check_vec(graph->ik[0].forward, math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(graph->ik[0].max_angle == doctest::Approx(core::math::half_pi));
    CHECK(graph->ik[1].root == "tail0");
    CHECK(graph->ik[1].iterations == 5);
    CHECK(graph->ik[2].ground.enabled);
    CHECK(graph->ik[2].ground.ray_up == doctest::Approx(0.4f));
    CHECK_FALSE(graph->ik[2].ground.align);
    CHECK(graph->ik[2].ground.layer_mask == 3u);
    CHECK(graph->find_ik("tail") == 1);
    CHECK(graph->foot_placement.pelvis == "hips");
    CHECK(graph->foot_placement.max_drop == doctest::Approx(0.25f));
    check_vec(graph->foot_placement.up, math::vec3{0.0f, 0.0f, 1.0f});

    const auto refused = [](const std::string& ik)
    {
        std::string error;
        CHECK(runtime::animation::parse_animation_graph(
                  R"({ "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "stand" } ] } ], "ik": [ )" +
                      ik + " ] }",
                  &error) == nullptr);
        return error;
    };
    CHECK(refused(R"({ "name": "a", "type": "ccd", "joint": "j" })").find("ccd") != std::string::npos);
    CHECK(refused(R"({ "name": "a", "type": "fabrik", "joint": "j" })").find("root") != std::string::npos);
    CHECK(refused(R"({ "name": "a", "type": "look_at", "joint": "j", "ground": {} })").find("ground") !=
          std::string::npos);
    CHECK(
        refused(R"({ "name": "a", "type": "look_at", "joint": "j" }, { "name": "a", "type": "look_at", "joint": "j" })")
            .find("twice") != std::string::npos);
}

TEST_CASE("ik: foot placement stands a foot on the ground under it and lowers the pelvis for a step down")
{
    runtime::scene scene;
    scene.init();
    runtime::node& character = scene.create_node(core::string_id{"character"});
    runtime::node& hips = scene.create_node(core::string_id{"hips"}, &character);
    runtime::animator_component animator{make_leg(), stand()};
    animator.bind_node(pelvis, hips);
    REQUIRE(animator.set_graph(leg_graph(true)));

    const auto rig = make_leg();
    float ground_height = -0.2f;
    math::vec3 ground_normal{0.0f, 1.0f, 0.0f};
    std::optional<math::vec3> asked_origin;
    const runtime::ground_query ground = [&](const math::vec3& origin,
                                             const math::vec3& direction,
                                             float distance,
                                             std::uint32_t) -> std::optional<runtime::ground_hit>
    {
        asked_origin = origin;
        const float travel = origin.y - ground_height;
        if (direction.y >= 0.0f || travel > distance)
        {
            return std::nullopt;
        }
        return runtime::ground_hit{math::vec3{origin.x, ground_height, origin.z}, ground_normal};
    };

    // A step down: the foot follows the ground and the pelvis comes down to let it.
    animator.prepare_ik(ground, 1.0 / 60.0);
    REQUIRE(asked_origin.has_value());
    check_vec(*asked_origin, math::vec3{0.0f, 0.5f, 0.0f});
    animator.advance(1.0 / 60.0);
    std::vector<math::trs> pose;
    animator.graph()->evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, -0.2f, 0.0f}, 1e-2);
    check_vec(animator.graph()->pelvis_offset(), math::vec3{0.0f, -0.2f, 0.0f});

    // A step up: the foot rises, the pelvis stays.
    ground_height = 0.1f;
    animator.prepare_ik(ground, 1.0 / 60.0);
    animator.graph()->evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.1f, 0.0f}, 1e-2);
    check_vec(animator.graph()->pelvis_offset(), math::vec3{0.0f, 0.0f, 0.0f});

    // A slope: the foot lies along it.
    ground_height = 0.0f;
    ground_normal = math::normalize(math::vec3{0.0f, 1.0f, 0.5f});
    animator.prepare_ik(ground, 1.0 / 60.0);
    animator.graph()->evaluate(pose);
    std::vector<math::trs> model;
    runtime::animation::model_pose(*rig, pose, model);
    check_vec(model[foot].rotation * math::vec3{0.0f, 1.0f, 0.0f}, ground_normal, 1e-2);

    // Nothing under the foot: it eases back to its animated place.
    ground_height = -5.0f;
    animator.prepare_ik(ground, 1.0 / 60.0);
    animator.graph()->evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.0f, 0.0f}, 1e-2);
    scene.quit();
}

TEST_CASE("ik: an animator aims a solver at a world position or a node through the skeleton's place in the world")
{
    runtime::scene scene;
    scene.init();
    runtime::node& character = scene.create_node(core::string_id{"character"});
    character.transform.set_trs(math::trs{.translation = math::vec3{5.0f, 0.0f, 0.0f}});
    runtime::node& hips = scene.create_node(core::string_id{"hips"}, &character);
    runtime::node& goal = scene.create_node(core::string_id{"goal"});
    goal.transform.set_trs(math::trs{.translation = math::vec3{5.0f, 0.4f, 0.1f}});

    runtime::animator_component animator{make_leg(), stand()};
    animator.bind_node(pelvis, hips);
    REQUIRE(animator.set_graph(leg_graph(false)));
    CHECK_FALSE(animator.set_ik_target("hand", math::vec3{0.0f, 0.0f, 0.0f}));

    const auto rig = make_leg();
    std::vector<math::trs> pose;
    REQUIRE(animator.set_ik_target("foot", math::vec3{5.0f, 0.3f, 0.2f}));
    animator.prepare_ik({}, 1.0 / 60.0);
    animator.graph()->evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.3f, 0.2f});

    REQUIRE(animator.set_ik_target("foot", goal));
    animator.prepare_ik({}, 1.0 / 60.0);
    animator.graph()->evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.4f, 0.1f});

    REQUIRE(animator.clear_ik_target("foot"));
    animator.prepare_ik({}, 1.0 / 60.0);
    animator.graph()->evaluate(pose);
    check_vec(position(*rig, pose, foot), math::vec3{0.0f, 0.0f, 0.0f});
    scene.quit();
}
