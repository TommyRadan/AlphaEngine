// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/ragdoll.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/physics/ragdoll.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;
    using runtime::animation::no_joint;
    using runtime::animation::skeleton_joint;

    skeleton_joint
    joint(const char* name, std::size_t parent, const math::vec3& translation, const math::quat& rotation = {})
    {
        return skeleton_joint{name, parent, math::trs{translation, rotation, math::vec3{1.0f, 1.0f, 1.0f}}};
    }

    // Half a figure standing on glTF's +Y: the hips, a spine, a head and the left arm and leg.
    runtime::animation::skeleton figure()
    {
        return runtime::animation::skeleton{std::vector<skeleton_joint>{
            joint("hips", no_joint, math::vec3{0.0f, 0.95f, 0.0f}),
            joint("spine", 0, math::vec3{0.0f, 0.15f, 0.0f}),
            joint("head", 1, math::vec3{0.0f, 0.5f, 0.0f}),
            joint("upper_arm_l", 1, math::vec3{0.0f, 0.4f, -0.27f}),
            joint("lower_arm_l", 3, math::vec3{0.0f, -0.3f, 0.0f}),
            joint("upper_leg_l", 0, math::vec3{0.0f, -0.05f, -0.11f}),
            joint("lower_leg_l", 5, math::vec3{0.0f, -0.42f, 0.0f}),
            joint("foot_l", 6, math::vec3{0.0f, -0.42f, 0.0f}),
        }};
    }

    assets::ragdoll_part part(const char* joint_name, assets::ragdoll_shape shape = assets::ragdoll_shape::capsule)
    {
        assets::ragdoll_part made;
        made.joint = joint_name;
        made.shape = shape;
        return made;
    }

    bool near(const math::vec3& a, const math::vec3& b, float tolerance = 1.0e-5f)
    {
        return math::length(a - b) <= tolerance;
    }

    const physics::ragdoll_part_definition& on(const physics::ragdoll_definition& definition, const char* joint_name)
    {
        for (const physics::ragdoll_part_definition& candidate : definition.parts)
        {
            if (candidate.joint_name == joint_name)
            {
                return candidate;
            }
        }
        FAIL("no part on " << joint_name);
        return definition.parts.front();
    }
} // namespace

TEST_CASE("ragdoll: the parts come parents first, each tied to the nearest ancestor that is a part")
{
    assets::ragdoll asset;
    asset.parts = {part("lower_leg_l"),
                   part("head", assets::ragdoll_shape::sphere),
                   part("upper_leg_l"),
                   part("hips", assets::ragdoll_shape::box)};
    const runtime::animation::skeleton skeleton = figure();
    std::string error;
    const std::optional<physics::ragdoll_definition> definition = physics::resolve_ragdoll(asset, skeleton, &error);
    REQUIRE_MESSAGE(definition.has_value(), error);
    REQUIRE(definition->parts.size() == 4);
    CHECK(definition->joint_count == skeleton.joint_count());
    CHECK(definition->parts[0].joint_name == "hips");
    CHECK(definition->parts[0].parent == -1);
    for (std::size_t i = 1; i < definition->parts.size(); ++i)
    {
        CAPTURE(definition->parts[i].joint_name);
        CHECK(definition->parts[i].parent >= 0);
        CHECK(static_cast<std::size_t>(definition->parts[i].parent) < i);
    }
    // The head's own parent, the spine, has no part: it ties to the hips, 0.65 above them.
    const physics::ragdoll_part_definition& head = on(*definition, "head");
    CHECK(definition->parts[static_cast<std::size_t>(head.parent)].joint_name == "hips");
    CHECK(near(head.parent_anchor, math::vec3{0.0f, 0.65f, 0.0f}));
    CHECK(near(head.bind_position, math::vec3{0.0f, 1.6f, 0.0f}));
    const physics::ragdoll_part_definition& shin = on(*definition, "lower_leg_l");
    CHECK(definition->parts[static_cast<std::size_t>(shin.parent)].joint_name == "upper_leg_l");
    CHECK(definition->part_of(skeleton.find_joint("lower_leg_l")) ==
          static_cast<int>(&shin - definition->parts.data()));
    CHECK(definition->part_of(skeleton.find_joint("spine")) == -1);
}

TEST_CASE("ragdoll: a capsule lies along its bone from the joint, and a leaf's bone goes on from its parent's")
{
    assets::ragdoll asset;
    asset.parts = {part("upper_leg_l"), part("lower_arm_l"), part("spine")};
    asset.parts[0].radius = 0.07f;
    asset.parts[1].radius = 0.05f;
    asset.parts[2].radius = 0.1f;
    asset.parts[2].to = "head";
    asset.parts[2].length = 0.6f;
    // Three separate trees: give them a common root.
    asset.parts.push_back(part("hips", assets::ragdoll_shape::box));
    std::string error;
    const std::optional<physics::ragdoll_definition> definition = physics::resolve_ragdoll(asset, figure(), &error);
    REQUIRE_MESSAGE(definition.has_value(), error);

    // The thigh's bone runs 0.42 down to the knee: a capsule of that length, caps included.
    const physics::ragdoll_part_definition& thigh = on(*definition, "upper_leg_l");
    CHECK(thigh.half_height == doctest::Approx(0.21f - 0.07f));
    CHECK(near(thigh.center, math::vec3{0.0f, -0.21f, 0.0f}));
    CHECK(near(thigh.shape_rotation * math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{0.0f, -1.0f, 0.0f}));
    CHECK(near(thigh.axis, math::vec3{0.0f, -1.0f, 0.0f}));
    CHECK(std::fabs(math::dot(thigh.axis, thigh.normal)) < 1.0e-5f);

    // The forearm has no child: its bone goes on 0.3 down from the elbow, as the upper arm's does.
    const physics::ragdoll_part_definition& forearm = on(*definition, "lower_arm_l");
    CHECK(near(forearm.center, math::vec3{0.0f, -0.15f, 0.0f}));
    CHECK(forearm.half_height == doctest::Approx(0.15f - 0.05f));

    // The spine's `to` and `length` override the bone: towards the head, 0.6 long.
    const physics::ragdoll_part_definition& spine = on(*definition, "spine");
    CHECK(near(spine.center, math::vec3{0.0f, 0.3f, 0.0f}));
    CHECK(spine.half_height == doctest::Approx(0.3f - 0.1f));

    // A box sits halfway along the bone to the first child, here the spine.
    const physics::ragdoll_part_definition& hips = on(*definition, "hips");
    CHECK(near(hips.center, math::vec3{0.0f, 0.075f, 0.0f}));
}

TEST_CASE("ragdoll: a part without a mass weighs its volume at the ragdoll's density")
{
    assets::ragdoll asset;
    asset.density = 500.0f;
    asset.parts = {
        part("hips", assets::ragdoll_shape::box), part("head", assets::ragdoll_shape::sphere), part("upper_leg_l")};
    asset.parts[0].half_extents = math::vec3{0.1f, 0.2f, 0.3f};
    asset.parts[1].radius = 0.1f;
    asset.parts[2].mass = 7.5f;
    const std::optional<physics::ragdoll_definition> definition = physics::resolve_ragdoll(asset, figure());
    REQUIRE(definition.has_value());
    CHECK(on(*definition, "hips").mass == doctest::Approx(8.0f * 0.1f * 0.2f * 0.3f * 500.0f));
    CHECK(on(*definition, "head").mass == doctest::Approx(4.0f / 3.0f * math::pi * 0.001f * 500.0f));
    CHECK(on(*definition, "upper_leg_l").mass == doctest::Approx(7.5f));
}

TEST_CASE("ragdoll: a constraint's frame meets its parent's at the bind pose, in each body's frame")
{
    // A joint turned in the bind pose: the spine leans a quarter turn about Z.
    const math::quat lean = math::normalize(math::quat_from_euler(math::vec3{0.0f, 0.0f, math::half_pi}));
    const runtime::animation::skeleton skeleton{std::vector<skeleton_joint>{
        joint("hips", no_joint, math::vec3{0.0f, 1.0f, 0.0f}),
        joint("spine", 0, math::vec3{0.0f, 0.2f, 0.0f}, lean),
        joint("head", 1, math::vec3{0.5f, 0.0f, 0.0f}),
    }};
    assets::ragdoll asset;
    asset.parts = {
        part("hips", assets::ragdoll_shape::sphere), part("spine"), part("head", assets::ragdoll_shape::sphere)};
    asset.parts[1].constraint = assets::ragdoll_constraint::hinge;
    asset.parts[1].axis = math::vec3{0.0f, 0.0f, 1.0f};
    asset.parts[1].normal = math::vec3{1.0f, 1.0f, 0.0f};
    asset.parts[1].limit_min = -30.0f;
    asset.parts[1].limit_max = 120.0f;
    asset.parts[2].cone_angle_y = 20.0f;
    asset.parts[2].twist_min = -10.0f;
    asset.parts[2].twist_max = 15.0f;
    std::string error;
    const std::optional<physics::ragdoll_definition> definition = physics::resolve_ragdoll(asset, skeleton, &error);
    REQUIRE_MESSAGE(definition.has_value(), error);

    const physics::ragdoll_part_definition& spine = on(*definition, "spine");
    CHECK(spine.constraint == assets::ragdoll_constraint::hinge);
    CHECK(near(spine.anchor, math::vec3{}));
    CHECK(near(spine.axis, math::vec3{0.0f, 0.0f, 1.0f}));
    CHECK(near(spine.normal, math::normalize(math::vec3{1.0f, 1.0f, 0.0f})));
    CHECK(near(spine.parent_anchor, math::vec3{0.0f, 0.2f, 0.0f}));
    // The same axes seen from the hips, which are not turned: turned by the lean.
    CHECK(near(spine.parent_axis, lean * spine.axis));
    CHECK(near(spine.parent_normal, lean * spine.normal));
    CHECK(spine.limit_min == doctest::Approx(-30.0f * math::pi / 180.0f));
    CHECK(spine.limit_max == doctest::Approx(120.0f * math::pi / 180.0f));
    // The spine's bone points at the head: +X in its own frame, along +Y in the model.
    CHECK(near(spine.shape_rotation * math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{1.0f, 0.0f, 0.0f}));
    CHECK(near(spine.bind_rotation * math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}));

    // The head, a leaf, twists about its bone, which goes on from the spine's: +X in the spine's frame.
    const physics::ragdoll_part_definition& head = on(*definition, "head");
    CHECK(near(head.axis, math::vec3{1.0f, 0.0f, 0.0f}));
    CHECK(near(head.parent_anchor, math::vec3{0.5f, 0.0f, 0.0f}));
    CHECK(near(head.parent_axis, math::vec3{1.0f, 0.0f, 0.0f}));
    CHECK(head.cone_angle_y == doctest::Approx(20.0f * math::pi / 180.0f));
    CHECK(head.twist_min == doctest::Approx(-10.0f * math::pi / 180.0f));
    CHECK(head.twist_max == doctest::Approx(15.0f * math::pi / 180.0f));
}

TEST_CASE("ragdoll: an asset that does not fit the skeleton is refused with the reason")
{
    const runtime::animation::skeleton skeleton = figure();
    std::vector<assets::ragdoll> broken;
    // A joint the skeleton lacks.
    broken.emplace_back().parts = {part("tail")};
    // A `to` that names the joint itself, or nothing.
    broken.emplace_back().parts = {part("hips")};
    broken.back().parts[0].to = "hips";
    broken.emplace_back().parts = {part("hips")};
    broken.back().parts[0].to = "wing";
    // Two trees: the arm and the leg meet only at joints that are no part.
    broken.emplace_back().parts = {part("upper_arm_l"), part("upper_leg_l")};
    // No part at all.
    broken.emplace_back();
    for (const assets::ragdoll& asset : broken)
    {
        std::string error;
        CHECK_FALSE(physics::resolve_ragdoll(asset, skeleton, &error).has_value());
        CHECK_FALSE(error.empty());
    }

    // A capsule on a joint with no bone at all: neither a child nor a parent.
    const runtime::animation::skeleton lone{std::vector<skeleton_joint>{joint("root", no_joint, math::vec3{})}};
    assets::ragdoll capsule;
    capsule.parts = {part("root")};
    std::string error;
    CHECK_FALSE(physics::resolve_ragdoll(capsule, lone, &error).has_value());
    CHECK(error.find("bone") != std::string::npos);
    capsule.parts[0].shape = assets::ragdoll_shape::sphere;
    CHECK(physics::resolve_ragdoll(capsule, lone).has_value());
}

TEST_CASE("ragdoll: a ragdoll file loads once while held, and a file that is no ragdoll does not load")
{
    tests::temporary_directory content;
    const auto robot_file = content.write_file("robot.ragdoll.json", R"({"parts": [{"joint": "hips"}]})");
    const auto broken_file = content.write_file("broken.ragdoll.json", R"({"parts": "none"})");

    std::shared_ptr<const physics::ragdoll_asset> first = physics::load_ragdoll(robot_file);
    REQUIRE(first != nullptr);
    REQUIRE(first->settings.parts.size() == 1);
    CHECK(first->settings.parts[0].joint == "hips");
    CHECK_FALSE(first->key.empty());
    CHECK(physics::load_ragdoll(robot_file) == first);

    first.reset();
    CHECK(physics::load_ragdoll(robot_file) != nullptr);

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(physics::load_ragdoll(broken_file) == nullptr);
    CHECK(physics::load_ragdoll(content.path() / "missing.ragdoll.json") == nullptr);
    CHECK(physics::make_ragdoll({})->key.empty());
}

namespace
{
    // Every part of the figure but the head and the forearm.
    physics::ragdoll_definition figure_definition()
    {
        assets::ragdoll asset;
        asset.parts = {part("hips", assets::ragdoll_shape::box),
                       part("spine"),
                       part("upper_arm_l"),
                       part("upper_leg_l"),
                       part("lower_leg_l"),
                       part("foot_l", assets::ragdoll_shape::sphere)};
        std::string error;
        std::optional<physics::ragdoll_definition> definition = physics::resolve_ragdoll(asset, figure(), &error);
        INFO(error);
        REQUIRE(definition.has_value());
        return *definition;
    }
} // namespace

TEST_CASE("ragdoll: a profile's regions drive the parts under their joints, a later region over an earlier")
{
    const physics::ragdoll_definition definition = figure_definition();
    assets::ragdoll_profile profile;
    profile.name = "upper_body";
    profile.drive = assets::ragdoll_drive{assets::ragdoll_drive_mode::kinematic, 1.0f, 1.0f, 0.0f};
    profile.regions.push_back(assets::ragdoll_region{
        "spine", true, assets::ragdoll_drive{assets::ragdoll_drive_mode::powered, 0.6f, 0.8f, 1.0f}});
    // The upper arm alone, over the spine's region; its children are not parts.
    profile.regions.push_back(assets::ragdoll_region{
        "upper_arm_l", false, assets::ragdoll_drive{assets::ragdoll_drive_mode::simulated, 0.0f, 1.0f, 0.5f}});
    // A joint the skeleton lacks reaches nothing.
    profile.regions.push_back(assets::ragdoll_region{"tail", true, assets::ragdoll_drive{}});

    const std::vector<physics::ragdoll_part_drive> drives =
        physics::resolve_ragdoll_profile(definition, figure(), profile);
    REQUIRE(drives.size() == definition.parts.size());
    const auto drive_of = [&](const char* joint_name) -> const physics::ragdoll_part_drive&
    { return drives[static_cast<std::size_t>(&on(definition, joint_name) - definition.parts.data())]; };
    CHECK(drive_of("hips").mode == physics::ragdoll_mode::kinematic);
    CHECK(drive_of("hips").blend == 0.0f);
    CHECK(drive_of("upper_leg_l").mode == physics::ragdoll_mode::kinematic);
    CHECK(drive_of("foot_l").mode == physics::ragdoll_mode::kinematic);
    CHECK(drive_of("spine").mode == physics::ragdoll_mode::powered);
    CHECK(drive_of("spine").strength == doctest::Approx(0.6f));
    CHECK(drive_of("spine").damping == doctest::Approx(0.8f));
    CHECK(drive_of("spine").blend == 1.0f);
    CHECK(drive_of("upper_arm_l").mode == physics::ragdoll_mode::simulated);
    CHECK(drive_of("upper_arm_l").blend == doctest::Approx(0.5f));
}

TEST_CASE("ragdoll: a hit's weakening starts whole, eases away and is gone at the recovery time")
{
    CHECK(physics::hit_weakness(0.8f, 0.0f, 1.0f) == doctest::Approx(0.8f));
    CHECK(physics::hit_weakness(0.8f, 0.5f, 1.0f) == doctest::Approx(0.4f));
    CHECK(physics::hit_weakness(0.8f, 1.0f, 1.0f) == 0.0f);
    CHECK(physics::hit_weakness(0.8f, 3.0f, 1.0f) == 0.0f);
    CHECK(physics::hit_weakness(0.8f, 0.0f, 0.0f) == 0.0f);
    CHECK(physics::hit_weakness(2.0f, 0.0f, 1.0f) == doctest::Approx(1.0f));
    // It eases out of the hit and into the recovery: slow at both ends, never rising.
    float before = physics::hit_weakness(1.0f, 0.0f, 1.0f);
    for (int i = 1; i <= 20; ++i)
    {
        const float now = physics::hit_weakness(1.0f, static_cast<float>(i) / 20.0f, 1.0f);
        CHECK(now <= before);
        before = now;
    }
    CHECK(1.0f - physics::hit_weakness(1.0f, 0.05f, 1.0f) < 0.01f);
    CHECK(physics::hit_weakness(1.0f, 0.95f, 1.0f) < 0.01f);
}

TEST_CASE("ragdoll: the balance holds over the feet and is lost past the margin or the tilt")
{
    const math::vec3 up{0.0f, 0.0f, 1.0f};
    const std::vector<math::dvec3> feet{{0.0, 0.15, 0.0}, {0.0, -0.15, 0.0}};
    // Between the feet, above them: no distance.
    CHECK(physics::support_distance({0.0, 0.0, 1.0}, feet, up) == doctest::Approx(0.0));
    // In front of the line between them.
    CHECK(physics::support_distance({0.3, 0.0, 1.0}, feet, up) == doctest::Approx(0.3));
    // Beyond one foot, along the line.
    CHECK(physics::support_distance({0.0, 0.25, 1.0}, feet, up) == doctest::Approx(0.1));
    // Three feet: inside the triangle, and outside it.
    const std::vector<math::dvec3> tripod{{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
    CHECK(physics::support_distance({0.2, 0.2, 0.5}, tripod, up) == doctest::Approx(0.0));
    CHECK(physics::support_distance({-0.5, 0.2, 0.5}, tripod, up) == doctest::Approx(0.5));
    CHECK(physics::support_distance({0.0, 0.0, 1.0}, std::vector<math::dvec3>{}, up) == 0.0);

    const float tilt = 0.7853982f;
    CHECK_FALSE(physics::balance_lost({0.1, 0.0, 1.0}, feet, up, up, 0.15f, tilt));
    CHECK(physics::balance_lost({0.2, 0.0, 1.0}, feet, up, up, 0.15f, tilt));
    // Leaning 60 degrees over the feet, past a 45 degree limit.
    const math::vec3 leaning{std::sin(1.0471976f), 0.0f, std::cos(1.0471976f)};
    CHECK(physics::balance_lost({0.0, 0.0, 1.0}, feet, up, leaning, 0.15f, tilt));
    const math::vec3 slight{std::sin(0.3f), 0.0f, std::cos(0.3f)};
    CHECK_FALSE(physics::balance_lost({0.0, 0.0, 1.0}, feet, up, slight, 0.15f, tilt));
}
