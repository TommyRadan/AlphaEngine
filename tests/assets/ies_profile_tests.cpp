// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include <assets/ies_profile.hpp>
#include <core/math/vec3.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    constexpr float pi = std::numbers::pi_v<float>;

    float radians(float degrees)
    {
        return degrees * pi / 180.0f;
    }

    // A downlight symmetric about its axis, in the LM-63-2002 form: 1000
    // cd straight down, falling to 0 at 90 degrees.
    constexpr const char* k_downlight = "IESNA:LM-63-2002\n"
                                        "[TEST] downlight\n"
                                        "[MANUFAC] AlphaEngine\n"
                                        "TILT=NONE\n"
                                        "1 1000 1 4 1 1 2 0.1 0.1 0\n"
                                        "1.0 1.0 20\n"
                                        "0 30 60 90\n"
                                        "0\n"
                                        "1000 800 300 0\n";

    // A fixture symmetric in each quadrant, with a multiplier of 2, its
    // numbers wrapped and comma-separated as some writers emit them.
    constexpr const char* k_quadrant = "IESNA91\n"
                                       "TILT=NONE\n"
                                       "1,-1,2,3,3,1,2,0,0,0\n"
                                       "1,1,10\n"
                                       "0,45,90\n"
                                       "0,45,90\n"
                                       "100,50,10\n"
                                       "200,100,20\n"
                                       "300,150,30\n";

    // A fixture measured all the way round at four horizontal angles,
    // stopping short of 360, so the last quarter wraps to the first.
    constexpr const char* k_full = "TILT=NONE\n"
                                   "1 -1 1 2 4 1 2 0 0 0\n"
                                   "1 1 10\n"
                                   "0 90\n"
                                   "0 90 180 270\n"
                                   "100 100\n"
                                   "200 200\n"
                                   "300 300\n"
                                   "400 400\n";

    assets::ies_profile parse(const char* text)
    {
        std::string error;
        std::optional<assets::ies_profile> profile = assets::parse_ies_profile(text, "test.ies", &error);
        INFO(error);
        REQUIRE(profile.has_value());
        return *profile;
    }
} // namespace

TEST_CASE("ies profile: reads a type C file symmetric about its axis")
{
    const assets::ies_profile profile = parse(k_downlight);
    CHECK(profile.vertical_angles.size() == 4);
    CHECK(profile.horizontal_angles.size() == 1);
    CHECK(profile.lumens_per_lamp == doctest::Approx(1000.0f));
    CHECK(profile.peak_candela == doctest::Approx(1000.0f));
    CHECK(profile.candela_at(0.0f, 0.0f) == doctest::Approx(1000.0f));
    CHECK(profile.candela_at(15.0f, 0.0f) == doctest::Approx(900.0f));
    // Every horizontal angle sees the same distribution.
    CHECK(profile.candela_at(45.0f, 123.0f) == doctest::Approx(550.0f));
    // No light above the horizon the file measures to.
    CHECK(profile.candela_at(120.0f, 0.0f) == 0.0f);
}

TEST_CASE("ies profile: expands each symmetry and applies the multiplier")
{
    const assets::ies_profile quadrant = parse(k_quadrant);
    CHECK(quadrant.peak_candela == doctest::Approx(600.0f));
    CHECK(quadrant.candela_at(0.0f, 0.0f) == doctest::Approx(200.0f));
    CHECK(quadrant.candela_at(0.0f, 90.0f) == doctest::Approx(600.0f));
    // 135 mirrors 45, 225 mirrors 135 and 315 mirrors 45.
    CHECK(quadrant.candela_at(45.0f, 135.0f) == doctest::Approx(quadrant.candela_at(45.0f, 45.0f)));
    CHECK(quadrant.candela_at(45.0f, 225.0f) == doctest::Approx(quadrant.candela_at(45.0f, 45.0f)));
    CHECK(quadrant.candela_at(45.0f, 315.0f) == doctest::Approx(quadrant.candela_at(45.0f, 45.0f)));
    CHECK(quadrant.candela_at(45.0f, 270.0f) == doctest::Approx(quadrant.candela_at(45.0f, 90.0f)));

    const std::string bilateral_text = "TILT=NONE\n"
                                       "1 -1 1 1 3 1 2 0 0 0\n"
                                       "1 1 10\n"
                                       "0\n"
                                       "0 90 180\n"
                                       "10 20 30\n";
    const assets::ies_profile bilateral = parse(bilateral_text.c_str());
    // Symmetric about the 0-180 plane: 270 mirrors 90.
    CHECK(bilateral.candela_at(0.0f, 270.0f) == doctest::Approx(20.0f));
    CHECK(bilateral.candela_at(0.0f, 315.0f) == doctest::Approx(15.0f));

    const assets::ies_profile full = parse(k_full);
    CHECK(full.candela_at(0.0f, 45.0f) == doctest::Approx(150.0f));
    // From the last angle back round to the first.
    CHECK(full.candela_at(0.0f, 315.0f) == doctest::Approx(250.0f));
    CHECK(full.candela_at(0.0f, -45.0f) == doctest::Approx(250.0f));
}

TEST_CASE("ies profile: skips an included tilt table")
{
    const std::string text = "IESNA:LM-63-1995\n"
                             "TILT=INCLUDE\n"
                             "1\n"
                             "3\n"
                             "0 45 90\n"
                             "1 0.9 0.8\n"
                             "1 1000 1 2 1 1 2 0 0 0\n"
                             "1 1 10\n"
                             "0 90\n"
                             "0\n"
                             "500 0\n";
    const assets::ies_profile profile = parse(text.c_str());
    CHECK(profile.peak_candela == doctest::Approx(500.0f));
    CHECK(profile.candela_at(45.0f, 0.0f) == doctest::Approx(250.0f));
}

TEST_CASE("ies profile: refuses what is not a type C file")
{
    std::string error;
    CHECK_FALSE(assets::parse_ies_profile("no tilt here\n1 2 3\n", "a.ies", &error).has_value());
    CHECK(error.find("TILT") != std::string::npos);

    const std::string type_b = "TILT=NONE\n1 -1 1 1 1 2 2 0 0 0\n1 1 10\n0\n0\n5\n";
    CHECK_FALSE(assets::parse_ies_profile(type_b, "b.ies", &error).has_value());
    CHECK(error.find("type C") != std::string::npos);

    const std::string short_values = "TILT=NONE\n1 -1 1 3 1 1 2 0 0 0\n1 1 10\n0 45 90\n0\n5 4\n";
    CHECK_FALSE(assets::parse_ies_profile(short_values, "c.ies", &error).has_value());

    const std::string descending = "TILT=NONE\n1 -1 1 2 1 1 2 0 0 0\n1 1 10\n90 0\n0\n5 4\n";
    CHECK_FALSE(assets::parse_ies_profile(descending, "d.ies", &error).has_value());
}

TEST_CASE("ies profile: the table holds the candela over the peak at its grid")
{
    const assets::ies_profile profile = parse(k_quadrant);
    const assets::ies_table table = assets::bake_ies_table(profile);
    REQUIRE(table.values.size() == static_cast<std::size_t>(assets::ies_table_width) * assets::ies_table_height);
    CHECK(table.peak_candela == doctest::Approx(600.0f));
    for (std::uint32_t row = 0; row < table.height; row += 9)
    {
        const float vertical = 180.0f * static_cast<float>(row) / static_cast<float>(table.height - 1);
        for (std::uint32_t column = 0; column < table.width; column += 5)
        {
            const float horizontal = 360.0f * static_cast<float>(column) / static_cast<float>(table.width);
            const float value = table.values[static_cast<std::size_t>(row) * table.width + column];
            CHECK(value == doctest::Approx(profile.candela_at(vertical, horizontal) / 600.0f));
            CHECK(value >= 0.0f);
            CHECK(value <= 1.0f);
        }
    }
    // Straight down at the horizontal angle 90, the profile's peak.
    CHECK(table.values[table.width / 4] == doctest::Approx(1.0f));
}

TEST_CASE("ies profile: the lookup filters the table bilinearly, wrapping round the axis")
{
    assets::ies_table table;
    table.values.assign(static_cast<std::size_t>(table.width) * table.height, 0.0f);
    for (std::uint32_t row = 0; row < table.height; ++row)
    {
        for (std::uint32_t column = 0; column < table.width; ++column)
        {
            table.values[static_cast<std::size_t>(row) * table.width + column] =
                static_cast<float>(column) + 1000.0f * static_cast<float>(row);
        }
    }
    const float column_step = 2.0f * pi / static_cast<float>(table.width);
    const float row_step = pi / static_cast<float>(table.height - 1);

    // At an entry, the entry itself.
    CHECK(assets::sample_ies_table(table, 3.0f * row_step, 5.0f * column_step) == doctest::Approx(3005.0f));
    // Halfway between four entries, their mean.
    CHECK(assets::sample_ies_table(table, 3.5f * row_step, 5.5f * column_step) == doctest::Approx(3505.5f));
    // Past the last column, back toward the first.
    const float last = static_cast<float>(table.width - 1);
    CHECK(assets::sample_ies_table(table, 0.0f, (last + 0.5f) * column_step) == doctest::Approx(0.5f * last));
    // A negative angle wraps as well.
    CHECK(assets::sample_ies_table(table, 0.0f, -0.5f * column_step) == doctest::Approx(0.5f * last));
    // Clamped at the zenith.
    const float top = 1000.0f * static_cast<float>(table.height - 1);
    CHECK(assets::sample_ies_table(table, pi + 0.1f, 0.0f) == doctest::Approx(top));
}

TEST_CASE("ies profile: a direction maps to its angles in the light's frame")
{
    const math::vec3 axis{0.0f, 0.0f, -1.0f};
    const math::vec3 tangent{1.0f, 0.0f, 0.0f};
    // cross(axis, tangent) is the horizontal angle 90.
    const math::vec3 ninety{0.0f, -1.0f, 0.0f};

    const assets::ies_direction down = assets::ies_angles(axis, axis, tangent);
    CHECK(down.vertical == doctest::Approx(0.0f));
    const assets::ies_direction up = assets::ies_angles(-axis, axis, tangent);
    CHECK(up.vertical == doctest::Approx(pi));

    const assets::ies_direction along = assets::ies_angles(tangent, axis, tangent);
    CHECK(along.vertical == doctest::Approx(pi / 2.0f));
    CHECK(along.horizontal == doctest::Approx(0.0f));
    const assets::ies_direction across = assets::ies_angles(ninety, axis, tangent);
    CHECK(across.horizontal == doctest::Approx(pi / 2.0f));
    const assets::ies_direction behind = assets::ies_angles(-tangent, axis, tangent);
    CHECK(behind.horizontal == doctest::Approx(pi));
    const assets::ies_direction back = assets::ies_angles(-ninety, axis, tangent);
    CHECK(back.horizontal == doctest::Approx(1.5f * pi));

    // Halfway down between the nadir and the tangent, with a tangent not
    // square to the axis, and none of them normalised.
    const assets::ies_direction slanted =
        assets::ies_angles(math::vec3{3.0f, 0.0f, -3.0f}, axis * 2.0f, math::vec3{2.0f, 0.0f, 1.0f});
    CHECK(slanted.vertical == doctest::Approx(radians(45.0f)));
    CHECK(slanted.horizontal == doctest::Approx(0.0f));
}

TEST_CASE("ies profile: the cooked table reads back as written")
{
    const assets::ies_table table = assets::bake_ies_table(parse(k_downlight));
    const std::vector<std::byte> bytes = assets::write_cooked_ies_table(table);
    std::string error;
    const std::optional<assets::ies_table> read = assets::read_cooked_ies_table(bytes, &error);
    INFO(error);
    REQUIRE(read.has_value());
    CHECK(read->peak_candela == table.peak_candela);
    CHECK(read->values == table.values);

    std::vector<std::byte> wrong = bytes;
    wrong[0] = std::byte{'X'};
    CHECK_FALSE(assets::read_cooked_ies_table(wrong, &error).has_value());
    const std::vector<std::byte> cut(bytes.begin(), bytes.begin() + 40);
    CHECK_FALSE(assets::read_cooked_ies_table(cut, &error).has_value());
}

TEST_CASE("ies profile: reads the reference fixtures")
{
    const std::filesystem::path fixtures = std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "ies";

    const std::string batwing_text = tests::read_file(fixtures / "batwing.ies");
    const assets::ies_profile batwing = parse(batwing_text.c_str());
    CHECK(batwing.vertical_angles.size() == 19);
    CHECK(batwing.horizontal_angles.size() == 1);
    CHECK(batwing.candela_at(0.0f, 0.0f) == doctest::Approx(600.0f));
    // The lobe peaks off the axis, between 35 and 40 degrees.
    CHECK(batwing.peak_candela == doctest::Approx(1194.0f));
    CHECK(batwing.candela_at(37.5f, 200.0f) == doctest::Approx(0.5f * (1194.0f + 1193.8f)));
    const assets::ies_table batwing_table = assets::bake_ies_table(batwing);
    CHECK(assets::sample_ies_table(batwing_table, 0.0f, 0.0f) == doctest::Approx(600.0f / 1194.0f));
    CHECK(assets::sample_ies_table(batwing_table, radians(120.0f), 1.0f) == 0.0f);

    const std::string washer_text = tests::read_file(fixtures / "wall_washer.ies");
    const assets::ies_profile washer = parse(washer_text.c_str());
    CHECK(washer.horizontal_angles.size() == 7);
    // Brighter toward the horizontal angle 0 than across it, mirrored on
    // the far side.
    CHECK(washer.candela_at(60.0f, 0.0f) > washer.candela_at(60.0f, 90.0f));
    CHECK(washer.candela_at(60.0f, 180.0f) == doctest::Approx(washer.candela_at(60.0f, 0.0f)));
    CHECK(washer.candela_at(60.0f, 300.0f) == doctest::Approx(washer.candela_at(60.0f, 60.0f)));
    CHECK(washer.candela_at(150.0f, 0.0f) == 0.0f);
}
