// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <limits>

#include <core/audio/audio_attenuation.hpp>

namespace
{
    core::audio_attenuation
    curve(core::audio_distance_curve shape, float min_distance, float max_distance, float rolloff = 1.0f)
    {
        core::audio_attenuation attenuation;
        attenuation.curve = shape;
        attenuation.min_distance = min_distance;
        attenuation.max_distance = max_distance;
        attenuation.rolloff = rolloff;
        return attenuation;
    }
} // namespace

TEST_CASE("audio attenuation: every curve has a name that reads back as the curve")
{
    for (const core::audio_distance_curve shape : {core::audio_distance_curve::linear,
                                                   core::audio_distance_curve::inverse,
                                                   core::audio_distance_curve::exponential,
                                                   core::audio_distance_curve::custom})
    {
        CHECK(core::audio_distance_curve_from_string(core::to_string(shape)) == shape);
    }
    CHECK_FALSE(core::audio_distance_curve_from_string("logarithmic").has_value());
}

TEST_CASE("audio attenuation: the linear curve falls from the minimum distance to silence at the maximum")
{
    const core::audio_attenuation linear = curve(core::audio_distance_curve::linear, 2.0f, 12.0f);
    CHECK(core::attenuation_gain(linear, 0.0f) == 1.0f);
    CHECK(core::attenuation_gain(linear, 2.0f) == 1.0f);
    CHECK(core::attenuation_gain(linear, 7.0f) == doctest::Approx(0.5f));
    CHECK(core::attenuation_gain(linear, 12.0f) == 0.0f);
    CHECK(core::attenuation_gain(linear, 100.0f) == 0.0f);
    // The rolloff bends it: halfway, a rolloff of 2 gives a quarter.
    CHECK(core::attenuation_gain(curve(core::audio_distance_curve::linear, 2.0f, 12.0f, 2.0f), 7.0f) ==
          doctest::Approx(0.25f));
}

TEST_CASE("audio attenuation: the inverse curve falls as one over the distance and holds at the maximum")
{
    const core::audio_attenuation inverse = curve(core::audio_distance_curve::inverse, 1.0f, 20.0f);
    CHECK(core::attenuation_gain(inverse, 0.5f) == 1.0f);
    CHECK(core::attenuation_gain(inverse, 2.0f) == doctest::Approx(0.5f));
    CHECK(core::attenuation_gain(inverse, 10.0f) == doctest::Approx(0.1f));
    CHECK(core::attenuation_gain(inverse, 20.0f) == doctest::Approx(0.05f));
    CHECK(core::attenuation_gain(inverse, 200.0f) == doctest::Approx(0.05f));
}

TEST_CASE("audio attenuation: the exponential curve falls as a power of the distance and holds at the maximum")
{
    const core::audio_attenuation exponential = curve(core::audio_distance_curve::exponential, 1.0f, 16.0f, 2.0f);
    CHECK(core::attenuation_gain(exponential, 1.0f) == 1.0f);
    CHECK(core::attenuation_gain(exponential, 2.0f) == doctest::Approx(0.25f));
    CHECK(core::attenuation_gain(exponential, 4.0f) == doctest::Approx(1.0f / 16.0f));
    CHECK(core::attenuation_gain(exponential, 64.0f) == doctest::Approx(1.0f / 256.0f));
}

TEST_CASE("audio attenuation: a custom curve interpolates its points, sorted by distance")
{
    core::audio_attenuation custom = curve(core::audio_distance_curve::custom, 1.0f, 50.0f);
    CHECK(core::attenuation_gain(custom, 30.0f) == 1.0f);

    custom.points[0] = {10.0f, 0.2f};
    custom.points[1] = {2.0f, 1.0f};
    custom.points[2] = {20.0f, 0.0f};
    custom.point_count = 3;
    custom = core::sanitize(custom);
    CHECK(custom.points[0].distance == 2.0f);
    CHECK(custom.points[2].distance == 20.0f);
    CHECK(core::attenuation_gain(custom, 0.0f) == 1.0f);
    CHECK(core::attenuation_gain(custom, 6.0f) == doctest::Approx(0.6f));
    CHECK(core::attenuation_gain(custom, 15.0f) == doctest::Approx(0.1f));
    CHECK(core::attenuation_gain(custom, 40.0f) == 0.0f);
}

TEST_CASE("audio attenuation: sanitize makes the distances usable and drops points that are not")
{
    core::audio_attenuation broken = curve(core::audio_distance_curve::custom, -3.0f, -1.0f, -2.0f);
    broken.points[0] = {std::numeric_limits<float>::quiet_NaN(), 1.0f};
    broken.points[1] = {5.0f, -1.0f};
    broken.point_count = 2;
    const core::audio_attenuation fixed = core::sanitize(broken);
    CHECK(fixed.min_distance == 0.0f);
    CHECK(fixed.max_distance > fixed.min_distance);
    CHECK(fixed.rolloff == 0.0f);
    REQUIRE(fixed.point_count >= 1);
    CHECK(fixed.points[0].distance == 5.0f);
    CHECK(fixed.points[0].gain == 0.0f);
    CHECK(fixed.point_count == 1);

    // A count past the array's size reads only the array.
    broken.point_count = 40;
    CHECK(core::sanitize(broken).point_count <= core::k_max_audio_curve_points);
}
