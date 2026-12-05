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
