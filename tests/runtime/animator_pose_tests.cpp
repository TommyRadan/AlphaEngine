// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

// The animator's pose override, what a ragdoll lays over the animation: the
// joints it names posed in the skeleton's model space, blended by its weight,
// with the joints under them following, and the frames a ragdoll reads.

namespace
{
    namespace math = core::math;
    using runtime::animation::skeleton_joint;

    // A turn of @p radians about +Z.
    math::quat turn_z(float radians)
    {
        return math::quat{std::cos(radians * 0.5f), 0.0f, 0.0f, std::sin(radians * 0.5f)};
    }

    void check_near(const math::vec3& actual, const math::vec3& expected, float tolerance = 1.0e-4f)
    {
        CAPTURE(actual.x);
        CAPTURE(actual.y);
        CAPTURE(actual.z);
        CAPTURE(expected.x);
        CAPTURE(expected.y);
        CAPTURE(expected.z);
        CHECK(math::length(actual - expected) < tolerance);
    }

    // "hips" 1 above the model's origin, "arm" 1 along +X from it and "hand" 1 further, each bound to a node of
    // its name under "frame" that stands at its bind pose, as a spawned model's do; no clip animates them.
    struct arm_fixture
    {
        arm_fixture()
        {
            scene.init();
            std::vector<skeleton_joint> joints(3);
            joints[0].name = "hips";
            joints[0].bind_pose.translation = math::vec3{0.0f, 0.0f, 1.0f};
            joints[1].name = "arm";
            joints[1].parent = 0;
            joints[1].bind_pose.translation = math::vec3{1.0f, 0.0f, 0.0f};
            joints[2].name = "hand";
            joints[2].parent = 1;
            joints[2].bind_pose.translation = math::vec3{1.0f, 0.0f, 0.0f};
            skeleton = std::make_shared<const runtime::animation::skeleton>(std::move(joints));

            frame = &scene.create_node(core::string_id{"frame"});
            hips = &scene.create_node(core::string_id{"hips"}, frame);
            arm = &scene.create_node(core::string_id{"arm"}, hips);
            hand = &scene.create_node(core::string_id{"hand"}, arm);
            hips->transform.set_position(math::vec3{0.0f, 0.0f, 1.0f});
            arm->transform.set_position(math::vec3{1.0f, 0.0f, 0.0f});
            hand->transform.set_position(math::vec3{1.0f, 0.0f, 0.0f});
        }

        ~arm_fixture()
        {
            scene.quit();
        }

        arm_fixture(const arm_fixture&) = delete;
        arm_fixture& operator=(const arm_fixture&) = delete;

        runtime::animator_component& attach(const math::quat& pre_rotation = {})
        {
            runtime::animator_component animator{skeleton, {}};
            animator.bind_node(0, *hips, pre_rotation);
            animator.bind_node(1, *arm);
            animator.bind_node(2, *hand);
            hips->add_component(std::move(animator));
            return *hips->get_component<runtime::animator_component>();
        }

        runtime::scene scene;
        std::shared_ptr<const runtime::animation::skeleton> skeleton;
        runtime::node* frame{nullptr};
        runtime::node* hips{nullptr};
        runtime::node* arm{nullptr};
        runtime::node* hand{nullptr};
    };
} // namespace

TEST_CASE("animator: a pose override poses its joints in model space by its weight, the joints under them following")
{
    arm_fixture fixture;
    runtime::animator_component& animator = fixture.attach();
    CHECK_FALSE(animator.has_pose_override());

    // The arm turned a quarter about +Z where it stands: the hand, which keeps its local pose, swings to +Y.
    const std::vector<std::size_t> joints{1};
    std::vector<math::trs> poses(1);
    poses[0].translation = math::vec3{1.0f, 0.0f, 1.0f};
    poses[0].rotation = turn_z(math::half_pi);
    animator.set_pose_override(joints, poses, 1.0f);
    CHECK(animator.has_pose_override());
    animator.apply(1.0);
    check_near(fixture.arm->world_position(), math::vec3{1.0f, 0.0f, 1.0f});
    check_near(fixture.hand->world_position(), math::vec3{1.0f, 1.0f, 1.0f});

    // Half the weight: half the turn.
    animator.set_pose_override(joints, poses, 0.5f);
    animator.apply(1.0);
    const float eighth = math::half_pi * 0.5f;
    check_near(fixture.hand->world_position(), math::vec3{1.0f + std::cos(eighth), std::sin(eighth), 1.0f});

    // Moved and turned: the arm goes where the pose puts it, its hand with it.
    poses[0].translation = math::vec3{0.0f, 2.0f, 0.5f};
    animator.set_pose_override(joints, poses, 1.0f);
    animator.apply(1.0);
    check_near(fixture.arm->world_position(), math::vec3{0.0f, 2.0f, 0.5f});
    check_near(fixture.hand->world_position(), math::vec3{0.0f, 3.0f, 0.5f});
    check_near(fixture.hips->world_position(), math::vec3{0.0f, 0.0f, 1.0f});

    // Cleared, the joint no clip animates goes back to its bind pose.
    animator.clear_pose_override();
    CHECK_FALSE(animator.has_pose_override());
    animator.apply(1.0);
    check_near(fixture.arm->world_position(), math::vec3{1.0f, 0.0f, 1.0f});
    check_near(fixture.hand->world_position(), math::vec3{2.0f, 0.0f, 1.0f});

    // A joint past the skeleton's end is skipped.
    const std::vector<std::size_t> outside{7};
    animator.set_pose_override(outside, poses, 1.0f);
    CHECK_FALSE(animator.has_pose_override());
}

TEST_CASE("animator: model_to_world is the top joint's node's parent turned by its binding, and the animated pose "
          "leaves out the override")
{
    arm_fixture fixture;
    fixture.frame->transform.set_position(math::vec3{5.0f, 0.0f, 0.0f});
    fixture.frame->transform.set_quaternion(turn_z(math::half_pi));
    const math::quat pre_rotation{std::cos(0.25f), std::sin(0.25f), 0.0f, 0.0f};
    runtime::animator_component& animator = fixture.attach(pre_rotation);

    const math::mat4 expected = fixture.frame->world_matrix() * math::to_mat4(pre_rotation);
    for (std::size_t joint = 0; joint < 3; ++joint)
    {
        const math::mat4 actual = animator.model_to_world(joint);
        for (int i = 0; i < 16; ++i)
        {
            CHECK(actual.m[i] == doctest::Approx(expected.m[i]).epsilon(1.0e-5));
        }
    }
    CHECK(animator.bound_node(2) == fixture.hand);
    CHECK(animator.bound_node(7) == nullptr);

    std::vector<math::trs> poses(1);
    poses[0].translation = math::vec3{0.0f, 3.0f, 0.0f};
    animator.set_pose_override(std::vector<std::size_t>{2}, poses, 1.0f);
    animator.apply(1.0);
    std::vector<math::mat4> model;
    animator.animated_model_pose(model);
    REQUIRE(model.size() == 3);
    // The bind pose, not the override: the hand 2 along +X from the hips.
    CHECK(model[2].m[12] == doctest::Approx(2.0f));
    CHECK(model[2].m[13] == doctest::Approx(0.0f));
    CHECK(model[2].m[14] == doctest::Approx(1.0f));
}
