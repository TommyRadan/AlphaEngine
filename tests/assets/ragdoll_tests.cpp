// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/ragdoll.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

using assets::ragdoll_constraint;
using assets::ragdoll_shape;

TEST_CASE("ragdoll asset: a file's parts and shared values are read, and the keys it leaves out keep their defaults")
{
    const std::optional<assets::ragdoll> robot = assets::parse_ragdoll(R"({
        "forward": [1, 0, 0],
        "up": [0, 1, 0],
        "density": 800,
        "friction": 0.6,
        "restitution": 0.1,
        "linear_damping": 0.2,
        "angular_damping": 0.4,
        "joint_friction": 2.5,
        "parts": [
            {"joint": "hips", "shape": "box", "half_extents": [0.1, 0.12, 0.16], "mass": 12},
            {"joint": "spine", "radius": 0.14, "to": "head", "length": 0.6, "center": [0, 0.3, 0],
             "cone_angle_y": 25, "cone_angle_z": 20, "twist_min": -20, "twist_max": 15},
            {"joint": "lower_leg_l", "radius": 0.06, "mass": 4, "constraint": "hinge",
             "axis": [0, 0, 1], "normal": [1, 0, 0], "limit_min": 0, "limit_max": 140},
            {"joint": "head", "shape": "sphere", "radius": 0.15}
        ]
    })");
    REQUIRE(robot.has_value());
    CHECK(robot->forward.x == doctest::Approx(1.0f));
    CHECK(robot->forward.z == doctest::Approx(0.0f));
    CHECK(robot->density == doctest::Approx(800.0f));
    CHECK(robot->friction == doctest::Approx(0.6f));
    CHECK(robot->restitution == doctest::Approx(0.1f));
    CHECK(robot->linear_damping == doctest::Approx(0.2f));
    CHECK(robot->angular_damping == doctest::Approx(0.4f));
    CHECK(robot->joint_friction == doctest::Approx(2.5f));
    REQUIRE(robot->parts.size() == 4);

    const assets::ragdoll_part& hips = robot->parts[0];
    CHECK(hips.joint == "hips");
    CHECK(hips.to.empty());
    CHECK(hips.shape == ragdoll_shape::box);
    CHECK(hips.half_extents.y == doctest::Approx(0.12f));
    CHECK(hips.mass == doctest::Approx(12.0f));
    CHECK(hips.constraint == ragdoll_constraint::cone);

    const assets::ragdoll_part& spine = robot->parts[1];
    CHECK(spine.shape == ragdoll_shape::capsule);
    CHECK(spine.to == "head");
    CHECK(spine.radius == doctest::Approx(0.14f));
    REQUIRE(spine.length.has_value());
    CHECK(*spine.length == doctest::Approx(0.6f));
    REQUIRE(spine.center.has_value());
    CHECK(spine.center->y == doctest::Approx(0.3f));
    CHECK(spine.mass == doctest::Approx(0.0f));
    CHECK(spine.cone_angle_y == doctest::Approx(25.0f));
    CHECK(spine.cone_angle_z == doctest::Approx(20.0f));
    CHECK(spine.twist_min == doctest::Approx(-20.0f));
    CHECK(spine.twist_max == doctest::Approx(15.0f));
    CHECK_FALSE(spine.axis.has_value());

    const assets::ragdoll_part& knee = robot->parts[2];
    CHECK(knee.constraint == ragdoll_constraint::hinge);
    REQUIRE(knee.axis.has_value());
    CHECK(knee.axis->z == doctest::Approx(1.0f));
    REQUIRE(knee.normal.has_value());
    CHECK(knee.normal->x == doctest::Approx(1.0f));
    CHECK(knee.limit_min == doctest::Approx(0.0f));
    CHECK(knee.limit_max == doctest::Approx(140.0f));

    CHECK(robot->parts[3].shape == ragdoll_shape::sphere);

    const std::optional<assets::ragdoll> plain = assets::parse_ragdoll(R"({"parts": [{"joint": "root"}]})");
    REQUIRE(plain.has_value());
    assets::ragdoll expected;
    expected.parts.push_back(assets::ragdoll_part{.joint = "root"});
    CHECK(*plain == expected);
    CHECK(plain->forward.z == doctest::Approx(1.0f));
    CHECK(plain->up.y == doctest::Approx(1.0f));
}

TEST_CASE("ragdoll asset: an unknown key is a warning, not a failure")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    CHECK(
        assets::parse_ragdoll(R"({"colour": "red", "parts": [{"joint": "root", "stiffness": 3}]})", "odd.ragdoll.json")
            .has_value());
}

TEST_CASE("ragdoll asset: text that is no ragdoll is refused with the reason")
{
    const char* const broken[] = {
        "not json",
        "[1, 2]",
        "{}",
        R"({"parts": []})",
        R"({"parts": {"joint": "root"}})",
        R"({"parts": [{"shape": "box"}]})",
        R"({"parts": [{"joint": ""}]})",
        R"({"parts": [{"joint": 3}]})",
        R"({"parts": [{"joint": "root"}, {"joint": "root"}]})",
        R"({"parts": [{"joint": "root", "shape": "cylinder"}]})",
        R"({"parts": [{"joint": "root", "constraint": "ball"}]})",
        R"({"parts": [{"joint": "root", "radius": 0}]})",
        R"({"parts": [{"joint": "root", "radius": -0.1}]})",
        R"({"parts": [{"joint": "root", "length": 0}]})",
        R"({"parts": [{"joint": "root", "mass": -1}]})",
        R"({"parts": [{"joint": "root", "half_extents": [0.1, 0, 0.1]}]})",
        R"({"parts": [{"joint": "root", "half_extents": [0.1, 0.1]}]})",
        R"({"parts": [{"joint": "root", "axis": [0, 0, 0]}]})",
        R"({"parts": [{"joint": "root", "center": ["a", 0, 0]}]})",
        R"({"parts": [{"joint": "root", "cone_angle_y": 200}]})",
        R"({"parts": [{"joint": "root", "twist_min": 30, "twist_max": 10}]})",
        R"({"parts": [{"joint": "root", "limit_min": 10, "limit_max": 90}]})",
        R"({"parts": [{"joint": "root", "limit_min": -90, "limit_max": -10}]})",
        R"({"forward": [0, 0, 0], "parts": [{"joint": "root"}]})",
        R"({"density": 0, "parts": [{"joint": "root"}]})",
        R"({"restitution": 1.5, "parts": [{"joint": "root"}]})",
        R"({"friction": "high", "parts": [{"joint": "root"}]})",
        R"({"joint_friction": -2, "parts": [{"joint": "root"}]})",
    };
    for (const char* text : broken)
    {
        CAPTURE(text);
        std::string error;
        CHECK_FALSE(assets::parse_ragdoll(text, "broken", &error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("ragdoll asset: every shape and constraint has the name a file gives it")
{
    CHECK(assets::ragdoll_shape_name(ragdoll_shape::capsule) == "capsule");
    CHECK(assets::ragdoll_shape_name(ragdoll_shape::sphere) == "sphere");
    CHECK(assets::ragdoll_shape_name(ragdoll_shape::box) == "box");
    CHECK(assets::ragdoll_constraint_name(ragdoll_constraint::cone) == "cone");
    CHECK(assets::ragdoll_constraint_name(ragdoll_constraint::hinge) == "hinge");
}

TEST_CASE("ragdoll asset: the asset database claims a .ragdoll.json file for the ragdoll importer")
{
    CHECK(assets::importer_for("physics/robot.ragdoll.json") == "ragdoll");
    CHECK(assets::importer_for("physics/ROBOT.RAGDOLL.JSON") == "ragdoll");
    CHECK(assets::importer_for("physics/robot.json").empty());
    CHECK(assets::default_import_settings("ragdoll").empty());
}

TEST_CASE("ragdoll asset: the cook copies a ragdoll that reads as one and reports one that does not")
{
    tests::temporary_directory source;
    source.write_file("physics/robot.ragdoll.json", R"({"parts": [{"joint": "hips", "shape": "box"}]})");
    source.write_file("physics/broken.ragdoll.json", R"({"parts": []})");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"physics/broken.ragdoll.json"});
    CHECK(report.copied == 1);
    CHECK(std::filesystem::exists(output.path() / "physics/robot.ragdoll.json"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "physics/broken.ragdoll.json"));
}

TEST_CASE("ragdoll asset: profiles and the balance are read, a region taking the profile's values it leaves out")
{
    std::string error;
    const std::optional<assets::ragdoll> robot = assets::parse_ragdoll(R"({
        "parts": [ { "joint": "hips", "shape": "box" }, { "joint": "spine" } ],
        "profiles": [
            { "name": "upper_body", "mode": "kinematic", "strength": 0.5, "blend": 0,
              "regions": [ { "joint": "spine", "mode": "powered", "blend": 1 },
                           { "joint": "head", "children": false, "damping": 2 } ] },
            { "name": "limp", "mode": "simulated" }
        ],
        "balance": { "feet": [ "foot_l", "foot_r" ], "tilt_joint": "spine", "margin": 0.2, "max_tilt": 40,
                     "recover": false }
    })",
                                                                       "robot",
                                                                       &error);
    INFO(error);
    REQUIRE(robot.has_value());
    REQUIRE(robot->profiles.size() == 2);
    const assets::ragdoll_profile* upper = assets::find_ragdoll_profile(*robot, "upper_body");
    REQUIRE(upper != nullptr);
    CHECK(upper->drive.mode == assets::ragdoll_drive_mode::kinematic);
    CHECK(upper->drive.strength == doctest::Approx(0.5f));
    CHECK(upper->drive.blend == 0.0f);
    REQUIRE(upper->regions.size() == 2);
    CHECK(upper->regions[0].joint == "spine");
    CHECK(upper->regions[0].include_children);
    CHECK(upper->regions[0].drive.mode == assets::ragdoll_drive_mode::powered);
    CHECK(upper->regions[0].drive.strength == doctest::Approx(0.5f));
    CHECK(upper->regions[0].drive.blend == 1.0f);
    CHECK_FALSE(upper->regions[1].include_children);
    CHECK(upper->regions[1].drive.mode == assets::ragdoll_drive_mode::kinematic);
    CHECK(upper->regions[1].drive.damping == doctest::Approx(2.0f));
    CHECK(assets::find_ragdoll_profile(*robot, "limp")->drive.mode == assets::ragdoll_drive_mode::simulated);
    CHECK(assets::find_ragdoll_profile(*robot, "missing") == nullptr);
    CHECK(robot->balance.enabled());
    CHECK(robot->balance.feet == std::vector<std::string>{"foot_l", "foot_r"});
    CHECK(robot->balance.tilt_joint == "spine");
    CHECK(robot->balance.margin == doctest::Approx(0.2f));
    CHECK(robot->balance.max_tilt == doctest::Approx(40.0f));
    CHECK_FALSE(robot->balance.recover);
    CHECK(robot->balance.rest_seconds == doctest::Approx(1.0f));

    const char* const parts = R"("parts": [ { "joint": "hips" } ])";
    CHECK_FALSE(
        assets::parse_ragdoll(std::string{"{"} + parts + R"(, "profiles": [ { "mode": "powered" } ] })", "x", &error));
    CHECK(error.find("name") != std::string::npos);
    CHECK_FALSE(assets::parse_ragdoll(
        std::string{"{"} + parts + R"(, "profiles": [ { "name": "a" }, { "name": "a" } ] })", "x", &error));
    CHECK(error.find("two profiles") != std::string::npos);
    CHECK_FALSE(assets::parse_ragdoll(
        std::string{"{"} + parts + R"(, "profiles": [ { "name": "a", "blend": 2 } ] })", "x", &error));
    CHECK_FALSE(assets::parse_ragdoll(std::string{"{"} + parts + R"(, "balance": { "margin": 1 } })", "x", &error));
    CHECK(error.find("feet") != std::string::npos);
}
