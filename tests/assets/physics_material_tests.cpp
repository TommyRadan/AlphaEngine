// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/physics_material.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

using assets::physics_combine;

TEST_CASE("physics material: a file's values and modes are read, and the keys it leaves out keep their defaults")
{
    const std::optional<assets::physics_material> ice = assets::parse_physics_material(
        R"({"friction": 0.02, "restitution": 0.1, "friction_combine": "minimum", "restitution_combine": "average"})");
    REQUIRE(ice.has_value());
    CHECK(ice->friction == doctest::Approx(0.02f));
    CHECK(ice->restitution == doctest::Approx(0.1f));
    CHECK(ice->friction_combine == physics_combine::minimum);
    CHECK(ice->restitution_combine == physics_combine::average);

    const std::optional<assets::physics_material> rubber = assets::parse_physics_material(R"({"restitution": 0.9})");
    REQUIRE(rubber.has_value());
    CHECK(rubber->friction == doctest::Approx(assets::physics_material{}.friction));
    CHECK(rubber->restitution == doctest::Approx(0.9f));
    CHECK(rubber->friction_combine == physics_combine::geometric_mean);
    CHECK(rubber->restitution_combine == physics_combine::maximum);

    // An unknown key is a warning, not a failure.
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    CHECK(assets::parse_physics_material(R"({"friction": 1, "colour": "red"})", "odd.physmat.json").has_value());
    CHECK(assets::parse_physics_material("{}") == assets::physics_material{});
}

TEST_CASE("physics material: text that is no material is refused with the reason")
{
    const char* const broken[] = {
        "not json",
        "[1, 2]",
        R"({"friction": "high"})",
        R"({"friction": -0.5})",
        R"({"restitution": 1.5})",
        R"({"friction_combine": "median"})",
        R"({"restitution_combine": 3})",
    };
    for (const char* text : broken)
    {
        CAPTURE(text);
        std::string error;
        CHECK_FALSE(assets::parse_physics_material(text, "broken", &error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("physics material: every combine mode has a name that reads back as it")
{
    for (const physics_combine mode : {physics_combine::average,
                                       physics_combine::geometric_mean,
                                       physics_combine::minimum,
                                       physics_combine::multiply,
                                       physics_combine::maximum})
    {
        CHECK(assets::physics_combine_from_name(assets::physics_combine_name(mode)) == mode);
    }
    CHECK_FALSE(assets::physics_combine_from_name("Maximum").has_value());
    CHECK_FALSE(assets::physics_combine_from_name("").has_value());
}

TEST_CASE("physics material: two values combine by the mode both name")
{
    CHECK(assets::combine_physics_values(physics_combine::average, 0.2f, physics_combine::average, 0.6f) ==
          doctest::Approx(0.4f));
    CHECK(assets::combine_physics_values(
              physics_combine::geometric_mean, 0.25f, physics_combine::geometric_mean, 1.0f) == doctest::Approx(0.5f));
    CHECK(assets::combine_physics_values(physics_combine::minimum, 0.2f, physics_combine::minimum, 0.6f) ==
          doctest::Approx(0.2f));
    CHECK(assets::combine_physics_values(physics_combine::multiply, 0.5f, physics_combine::multiply, 0.6f) ==
          doctest::Approx(0.3f));
    CHECK(assets::combine_physics_values(physics_combine::maximum, 0.2f, physics_combine::maximum, 0.6f) ==
          doctest::Approx(0.6f));
}

TEST_CASE("physics material: when the two modes differ, the later one in the list wins, whichever side names it")
{
    // Ice (minimum) on rubber (geometric mean): the ice's minimum wins, so the contact is as slippery as the ice.
    CHECK(assets::combine_physics_values(physics_combine::minimum, 0.02f, physics_combine::geometric_mean, 1.0f) ==
          doctest::Approx(0.02f));
    CHECK(assets::combine_physics_values(physics_combine::geometric_mean, 1.0f, physics_combine::minimum, 0.02f) ==
          doctest::Approx(0.02f));
    // Rubber's maximum restitution beats an average.
    CHECK(assets::combine_physics_values(physics_combine::average, 0.0f, physics_combine::maximum, 0.9f) ==
          doctest::Approx(0.9f));
    CHECK(assets::combine_physics_values(physics_combine::multiply, 0.5f, physics_combine::minimum, 0.25f) ==
          doctest::Approx(0.125f));
    CHECK(assets::combine_physics_values(physics_combine::average, 0.5f, physics_combine::geometric_mean, 0.5f) ==
          doctest::Approx(0.5f));
}

TEST_CASE("physics material: the asset database claims a .physmat.json file for the physics material importer")
{
    CHECK(assets::importer_for("surfaces/ice.physmat.json") == "physics_material");
    CHECK(assets::importer_for("surfaces/ICE.PHYSMAT.JSON") == "physics_material");
    CHECK(assets::importer_for("surfaces/ice.json").empty());
    CHECK(assets::default_import_settings("physics_material").empty());
}

TEST_CASE("physics material: the cook copies a material that reads as one and reports one that does not")
{
    tests::temporary_directory source;
    source.write_file("surfaces/ice.physmat.json", R"({"friction": 0.02, "friction_combine": "minimum"})");
    source.write_file("surfaces/broken.physmat.json", R"({"restitution": 4})");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"surfaces/broken.physmat.json"});
    CHECK(report.copied == 1);
    CHECK(std::filesystem::exists(output.path() / "surfaces/ice.physmat.json"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "surfaces/broken.physmat.json"));
}
