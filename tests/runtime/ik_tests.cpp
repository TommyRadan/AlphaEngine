// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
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

    // A walker: hips 0.8 above the floor (glTF +Y up, facing +Z) and two
    // legs, each a thigh 0.1 to the side, a knee 0.45 below it and a foot,
    // whose joint is its sole, 0.45 below that; the walk bends the knees to
    // stand the feet on the floor.
    constexpr std::size_t walker_hips = 0;
    constexpr std::size_t walker_feet[2] = {3, 6};
    constexpr float walker_side[2] = {0.1f, -0.1f};

    std::shared_ptr<const skeleton> make_walker()
    {
        std::vector<skeleton_joint> joints;
        skeleton_joint hips{.name = "hips"};
        hips.bind_pose.translation = math::vec3{0.0f, 0.8f, 0.0f};
        joints.push_back(hips);
        for (std::size_t leg = 0; leg < 2; ++leg)
        {
            const std::string name = leg == 0 ? "_l" : "_r";
            const std::size_t top = joints.size();
            skeleton_joint upper{.name = "thigh" + name, .parent = walker_hips};
            upper.bind_pose.translation = math::vec3{walker_side[leg], 0.0f, 0.0f};
            skeleton_joint middle{.name = "knee" + name, .parent = top};
            middle.bind_pose.translation = math::vec3{0.0f, -0.45f, 0.0f};
            skeleton_joint tip{.name = "foot" + name, .parent = top + 1};
            tip.bind_pose.translation = math::vec3{0.0f, -0.45f, 0.0f};
            joints.insert(joints.end(), {upper, middle, tip});
        }
        return std::make_shared<const skeleton>(std::move(joints));
    }

    // The walk: one step of each foot per cycle at walk_speed, the right
    // foot half a cycle behind the left, each foot on the ground for
    // walk_stance of the cycle, so both are on it as one lands and the other
    // leaves.
    constexpr float walk_speed = 1.3f;
    constexpr float walk_cycle = 1.0f;
    constexpr float walk_stance = 0.6f;

    // Where a foot stands, in model space, at @p phase (0..1) of the walk:
    // planted at first, sliding back under the hips as fast as the character
    // walks on so that it stays where it stands, then swinging through the
    // air to where it lands next, leaving and meeting the ground at rest.
    math::vec3 walk_foot(float phase, float side)
    {
        const float cycle_travel = walk_speed * walk_cycle;
        const float stance_travel = cycle_travel * walk_stance;
        if (phase < walk_stance)
        {
            return math::vec3{side, 0.0f, stance_travel * (0.5f - phase / walk_stance)};
        }
        const float swing = (phase - walk_stance) / (1.0f - walk_stance);
        return math::vec3{side,
                          0.12f * std::sin(core::math::pi * swing),
                          cycle_travel * (0.5f - 0.5f * std::cos(core::math::pi * swing)) - 0.5f * stance_travel -
                              (cycle_travel - stance_travel) * swing};
    }

    // The walk as a clip: the legs posed by the two-bone solver at each key.
    std::vector<std::shared_ptr<const animation_clip>> walk(const skeleton& rig)
    {
        constexpr int keys = 60;
        const math::vec3 knees_forward{0.0f, 0.0f, 1.0f};
        std::vector<runtime::animation::joint_track> tracks;
        for (const std::size_t foot_joint : walker_feet)
        {
            tracks.push_back(runtime::animation::joint_track{.joint = foot_joint - 2});
            tracks.push_back(runtime::animation::joint_track{.joint = foot_joint - 1});
        }
        for (int key = 0; key <= keys; ++key)
        {
            const float time = walk_cycle * static_cast<float>(key) / static_cast<float>(keys);
            std::vector<math::trs> pose = rig.bind_pose();
            for (std::size_t leg = 0; leg < 2; ++leg)
            {
                const float phase = std::fmod(time / walk_cycle + 0.5f * static_cast<float>(leg), 1.0f);
                const std::size_t foot_joint = walker_feet[leg];
                REQUIRE(runtime::animation::solve_two_bone(
                    rig, pose, foot_joint, walk_foot(phase, walker_side[leg]), &knees_forward, 1.0f));
                tracks[leg * 2].rotation.keys.push_back({.time = time, .value = pose[foot_joint - 2].rotation});
                tracks[leg * 2 + 1].rotation.keys.push_back({.time = time, .value = pose[foot_joint - 1].rotation});
            }
        }
        return {std::make_shared<const animation_clip>("walk", std::move(tracks))};
    }

    // The walker's graph: the walk, both feet on the ground, the hips as
    // foot placement's pelvis, at foot placement's default speed.
    std::shared_ptr<const runtime::animation::animation_graph> walker_graph()
    {
        return parse(R"({
            "layers": [ { "name": "base", "states": [ { "name": "walk", "motion": "walk" } ] } ],
            "ik": [ { "name": "foot_l", "type": "two_bone", "joint": "foot_l", "bend": [ 0, 0, 1 ], "ground": {} },
                    { "name": "foot_r", "type": "two_bone", "joint": "foot_r", "bend": [ 0, 0, 1 ], "ground": {} } ],
            "foot_placement": { "pelvis": "hips" }
        })");
    }

    // How far the walker's soles stood from the ground under them: the
    // planted foot's (the one foot on the ground while the other swings) on
    // average and at worst, and every foot's on the ground on average, the
    // frames each lands in among them.
    struct sole_gaps
    {
        float planted{0.0f};
        float worst{0.0f};
        float on_ground{0.0f};
    };

    // The ground at a distance along +Z: its height and its normal.
    struct ground_sample
    {
        float height{0.0f};
        math::vec3 normal{0.0f, 1.0f, 0.0f};
    };

    // Walks the walker straight along +Z over the ground @p ground_at gives,
    // with its floor (where its character controller holds it) at
    // @p floor_at, asked once a step before the feet are placed, and
    // measures how far its soles stand from the ground under them while it
    // is between @p from and @p to. The ground found under a foot is
    // @p ground_node's when given.
    sole_gaps walk_over(const std::function<ground_sample(float)>& ground_at,
                        const std::function<float(float)>& floor_at,
                        float from,
                        float to,
                        const runtime::node* ground_node = nullptr)
    {
        runtime::scene scene;
        scene.init();
        runtime::node& character = scene.create_node(core::string_id{"character"});
        runtime::node& hips = scene.create_node(core::string_id{"hips"}, &character);
        const auto rig = make_walker();
        runtime::animator_component animator{rig, walk(*rig)};
        animator.bind_node(walker_hips, hips);
        REQUIRE(animator.set_graph(walker_graph()));

        const runtime::ground_query ground = [&](const math::vec3& origin,
                                                 const math::vec3& direction,
                                                 float distance,
                                                 std::uint32_t) -> std::optional<runtime::ground_hit>
        {
            const ground_sample under = ground_at(origin.z);
            if (direction.y >= 0.0f || origin.y < under.height || origin.y - under.height > distance)
            {
                return std::nullopt;
            }
            return runtime::ground_hit{math::vec3{origin.x, under.height, origin.z}, under.normal, ground_node};
        };

        constexpr double step = 1.0 / 60.0;
        // A couple of metres on the flat first, for the feet to settle.
        const float start = from - 2.0f;
        sole_gaps gaps;
        int planted = 0;
        int on_ground = 0;
        std::vector<math::trs> pose;
        std::vector<math::trs> model;
        for (int frame = 1;; ++frame)
        {
            const double time = step * frame;
            const float z = start + walk_speed * static_cast<float>(time);
            if (z > to)
            {
                break;
            }
            character.transform.set_trs(math::trs{.translation = math::vec3{0.0f, floor_at(z), z}});
            animator.prepare_ik(ground, step);
            animator.advance(step);
            animator.graph()->evaluate(pose);
            if (z < from)
            {
                continue;
            }
            runtime::animation::model_pose(*rig, pose, model);
            bool down[2];
            float gap[2];
            for (std::size_t leg = 0; leg < 2; ++leg)
            {
                down[leg] = std::fmod(time / walk_cycle + 0.5 * static_cast<double>(leg), 1.0) < walk_stance;
                const math::vec3 local = model[walker_feet[leg]].translation;
                const math::vec4 sole = character.world_matrix() * math::vec4{local.x, local.y, local.z, 1.0f};
                gap[leg] = std::abs(sole.y - ground_at(sole.z).height);
                if (down[leg])
                {
                    gaps.on_ground += gap[leg];
                    ++on_ground;
                }
            }
            if (down[0] != down[1])
            {
                const float alone = gap[down[0] ? 0 : 1];
                gaps.planted += alone;
                gaps.worst = std::max(gaps.worst, alone);
                ++planted;
            }
        }
        scene.quit();
        REQUIRE(planted > 0);
        gaps.planted /= static_cast<float>(planted);
        gaps.on_ground /= static_cast<float>(on_ground);
        return gaps;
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
                  "ground": { "ray_up": 0.4, "ray_down": 0.6, "align": false, "layer_mask": 3,
                              "forward": [ 2, 0, 0 ], "heel": 0.05, "toe": 0.15 } } ],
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
    check_vec(graph->ik[2].ground.forward, math::vec3{1.0f, 0.0f, 0.0f});
    CHECK(graph->ik[2].ground.heel == doctest::Approx(0.05f));
    CHECK(graph->ik[2].ground.toe == doctest::Approx(0.15f));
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
    CHECK(refused(R"({ "name": "a", "type": "two_bone", "joint": "j", "ground": { "heel": -0.1 } })").find("heel") !=
          std::string::npos);
    CHECK(refused(R"({ "name": "a", "type": "two_bone", "joint": "j", "ground": { "forward": [ 0, 0, 0 ] } })")
              .find("forward") != std::string::npos);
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

TEST_CASE("ik: foot placement stands a foot on the tread under its toe or its heel, and on a slope under its tip")
{
    runtime::scene scene;
    scene.init();
    runtime::node& character = scene.create_node(core::string_id{"character"});
    runtime::node& hips = scene.create_node(core::string_id{"hips"}, &character);
    const auto rig = make_leg();
    runtime::animator_component animator{rig, stand()};
    animator.bind_node(pelvis, hips);
    // The foot reaches 0.05 behind its tip and 0.15 ahead of it, along +Z.
    REQUIRE(animator.set_graph(parse(R"({
        "layers": [ { "name": "base", "states": [ { "name": "stand", "motion": "stand" } ] } ],
        "ik": [ { "name": "foot", "type": "two_bone", "joint": "foot", "bend": [ 0, 0, 1 ],
                  "ground": { "ray_up": 0.5, "ray_down": 0.5, "forward": [ 0, 0, 1 ], "heel": 0.05, "toe": 0.15 } } ],
        "foot_placement": { "pelvis": "pelvis", "max_drop": 0.3, "speed": 100000 }
    })")));

    // The ground: a tread 0.15 high from @p edge on along +Z (or, when
    // @p rising is false, up to it), the floor elsewhere, or a slope.
    float edge = 0.0f;
    bool rising = true;
    bool slope = false;
    const float tilt = 0.25f;
    std::vector<math::vec3> asked;
    const runtime::ground_query ground = [&](const math::vec3& origin,
                                             const math::vec3& direction,
                                             float distance,
                                             std::uint32_t) -> std::optional<runtime::ground_hit>
    {
        asked.push_back(origin);
        if (direction.y >= 0.0f)
        {
            return std::nullopt;
        }
        if (slope)
        {
            const float height = tilt * origin.z;
            return origin.y - height > distance
                       ? std::nullopt
                       : std::optional<runtime::ground_hit>{runtime::ground_hit{
                             math::vec3{origin.x, height, origin.z}, math::normalize(math::vec3{0.0f, 1.0f, -tilt})}};
        }
        const float height = (origin.z >= edge) == rising ? 0.15f : 0.0f;
        return runtime::ground_hit{math::vec3{origin.x, height, origin.z}, math::vec3{0.0f, 1.0f, 0.0f}};
    };
    const auto foot_height = [&]
    {
        asked.clear();
        animator.prepare_ik(ground, 1.0 / 60.0);
        animator.advance(1.0 / 60.0);
        std::vector<math::trs> pose;
        animator.graph()->evaluate(pose);
        return position(*rig, pose, foot).y;
    };

    // The tip past a tread's edge, its toe on the tread: the foot stands on the tread, from three rays.
    edge = 0.1f;
    CHECK(foot_height() == doctest::Approx(0.15f).epsilon(1e-2));
    REQUIRE(asked.size() == 3);
    check_vec(asked[0], math::vec3{0.0f, 0.5f, 0.0f});
    check_vec(asked[1], math::vec3{0.0f, 0.5f, -0.05f});
    check_vec(asked[2], math::vec3{0.0f, 0.5f, 0.15f});
    // The toe short of the edge: the floor.
    edge = 0.2f;
    CHECK(foot_height() == doctest::Approx(0.0f).epsilon(1e-2));
    // Coming down, the heel still on the tread above.
    edge = -0.03f;
    rising = false;
    CHECK(foot_height() == doctest::Approx(0.15f).epsilon(1e-2));
    // On a slope the toe, uphill, does not lift the foot: each ray's plane is taken under the tip.
    slope = true;
    CHECK(foot_height() == doctest::Approx(0.0f).epsilon(1e-2));
    scene.quit();
}

TEST_CASE("ik: foot placement keeps the planted foot on stairs and a slope as the character climbs them")
{
    // Eight 0.15 m steps 0.3 m deep from z = 1 up to a landing. The
    // character's floor rises evenly along the treads' front edges, as a
    // character controller's rounded bottom rides them.
    static constexpr float rise = 0.15f;
    static constexpr float run = 0.3f;
    static constexpr float steps = 8.0f;
    const auto stairs = [](float z)
    { return ground_sample{z < 1.0f ? 0.0f : rise * std::min(std::floor((z - 1.0f) / run) + 1.0f, steps)}; };
    const auto stairs_floor = [](float z) { return std::clamp(rise * (z - 1.0f + run) / run, 0.0f, rise * steps); };
    const sole_gaps on_stairs = walk_over(stairs, stairs_floor, 1.0f - run, 1.0f + run * (steps - 1.0f));
    // The same stairs walked down, from the landing at their top.
    const auto down_stairs = [&stairs](float z) { return ground_sample{rise * steps - stairs(z).height}; };
    const auto down_floor = [&stairs_floor](float z) { return rise * steps - stairs_floor(z); };
    const sole_gaps down = walk_over(down_stairs, down_floor, 1.0f - run, 1.0f + run * (steps - 1.0f));

    // A 15 degree ramp from z = 1 up to a landing a metre higher, the floor on it.
    const float slope = std::tan(core::math::pi / 12.0f);
    const auto ramp_height = [slope](float z) { return std::clamp((z - 1.0f) * slope, 0.0f, 1.0f); };
    const auto ramp = [slope, ramp_height](float z)
    {
        const bool on_slope = z > 1.0f && z < 1.0f + 1.0f / slope;
        return ground_sample{ramp_height(z),
                             on_slope ? math::normalize(math::vec3{0.0f, 1.0f, -slope}) : math::vec3{0.0f, 1.0f, 0.0f}};
    };
    const sole_gaps on_ramp = walk_over(ramp, ramp_height, 1.0f, 1.0f + 1.0f / slope);

    INFO("stairs: the planted foot ",
         on_stairs.planted,
         " m on average, ",
         on_stairs.worst,
         " m at worst; every foot ",
         on_stairs.on_ground,
         " m");
    INFO("down the stairs: the planted foot ",
         down.planted,
         " m on average, ",
         down.worst,
         " m at worst; every foot ",
         down.on_ground,
         " m");
    INFO("ramp: the planted foot ",
         on_ramp.planted,
         " m on average, ",
         on_ramp.worst,
         " m at worst; every foot ",
         on_ramp.on_ground,
         " m");
    // The planted foot stands where it landed, on the ground.
    CHECK(on_stairs.planted < 0.0057f);
    CHECK(down.planted < 0.0057f);
    CHECK(on_ramp.planted < 0.0057f);
    // Every foot on the ground, the frames each lands in among them: a foot
    // that swings over a step's edge just before it lands still lands on
    // the tread it meets.
    CHECK(on_stairs.on_ground < 0.006f);
    CHECK(down.on_ground < 0.006f);
    CHECK(on_ramp.on_ground < 0.005f);
}

TEST_CASE("ik: foot placement keeps the planted foot on a lift that carries the character up")
{
    runtime::scene scene;
    scene.init();
    runtime::node& lift = scene.create_node(core::string_id{"lift"});
    // The walker walks across the lift, which from z = 1 on carries it up at
    // a metre a second: the floor is the lift's top, raised as the walker
    // goes, and the ground under every foot.
    const auto lift_floor = [&lift](float z)
    {
        const float height = std::max(z - 1.0f, 0.0f) / walk_speed;
        lift.transform.set_trs(math::trs{.translation = math::vec3{0.0f, height, 0.0f}});
        return height;
    };
    const auto lift_ground = [&lift](float) { return ground_sample{static_cast<float>(lift.world_position().y)}; };
    const sole_gaps riding = walk_over(lift_ground, lift_floor, 1.5f, 4.0f, &lift);
    scene.quit();

    INFO("the planted foot ", riding.planted, " m on average, ", riding.worst, " m at worst");
    CHECK(riding.planted < 0.01f);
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
