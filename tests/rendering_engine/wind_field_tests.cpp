// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/wind/wind_field.hpp>

// The wind's arithmetic, and that the block the shaders sample gives what
// the CPU's query does: sample_wind_block runs the shaders' own function
// (shaders/include/wind_field.hlsli) on the block as they are handed it.

namespace
{
    namespace math = core::math;
    using rendering_engine::mean_wind;
    using rendering_engine::pack_wind_block;
    using rendering_engine::sample_wind_block;
    using rendering_engine::wind_at;
    using rendering_engine::wind_block;
    using rendering_engine::wind_block_zones;
    using rendering_engine::wind_field;
    using rendering_engine::wind_settings;
    using rendering_engine::wind_zone;

    wind_field blowing(const wind_settings& settings)
    {
        wind_field field;
        field.set(settings, 0.0);
        return field;
    }

    // A wind without gusts, along +X, the same at any height.
    wind_settings steady(float speed)
    {
        wind_settings settings;
        settings.speed = speed;
        settings.gust_strength = 0.0f;
        settings.gust_turn = 0.0f;
        settings.height_exponent = 0.0f;
        return settings;
    }

    float distance_between(const math::vec3& a, const math::vec3& b)
    {
        return math::length(a - b);
    }

    // The points and times the samples are compared over.
    struct place
    {
        math::dvec3 position;
        double time;
    };

    std::vector<place> places(const math::dvec3& around)
    {
        std::vector<place> list;
        for (int i = 0; i < 400; ++i)
        {
            const double t = static_cast<double>(i);
            list.push_back({around + math::dvec3{std::sin(t * 12.9898) * 150.0,
                                                 std::sin(t * 78.233) * 150.0,
                                                 std::fabs(std::sin(t * 37.719)) * 60.0},
                            t * 0.37});
        }
        return list;
    }
} // namespace

TEST_CASE("wind: without a wind it is calm and its block is all zero")
{
    const wind_field calm;
    CHECK_FALSE(calm.active());
    CHECK(wind_at(calm, math::dvec3{3.0, 4.0, 5.0}, 2.0) == math::vec3{});
    CHECK(mean_wind(calm, 100.0f) == math::vec2{});

    const wind_block block = pack_wind_block(calm, 2.0, math::dvec3{}, math::vec3{});
    const auto* bytes = reinterpret_cast<const unsigned char*>(&block);
    CHECK(std::all_of(bytes, bytes + sizeof(block), [](unsigned char byte) { return byte == 0; }));
    CHECK(sample_wind_block(block, math::vec3{3.0f, 4.0f, 5.0f}) == math::vec3{});

    wind_field stopped = blowing(steady(5.0f));
    stopped.stop();
    CHECK(wind_at(stopped, math::dvec3{}, 0.0) == math::vec3{});
}

TEST_CASE("wind: a steady wind blows along its direction at its speed")
{
    wind_settings settings = steady(8.0f);
    settings.direction = math::vec2{3.0f, 4.0f}; // of any length
    const wind_field field = blowing(settings);
    for (const place& at : places(math::dvec3{}))
    {
        const math::vec3 wind = wind_at(field, at.position, at.time);
        CHECK(wind.x == doctest::Approx(4.8f));
        CHECK(wind.y == doctest::Approx(6.4f));
        CHECK(wind.z == 0.0f);
    }
}

TEST_CASE("wind: the block the shaders sample gives the wind the CPU finds")
{
    wind_settings settings;
    settings.direction = math::vec2{-0.6f, 0.8f};
    settings.speed = 11.0f;
    settings.gust_strength = 0.8f;
    settings.gust_size = 17.0f;
    settings.gust_turn = 40.0f;
    settings.height_exponent = 0.2f;
    settings.ground_height = -3.0f;
    settings.seed = 77;

    wind_field field = blowing(settings);
    wind_zone box;
    box.rotation = math::quat_from_euler(math::vec3{0.3f, -0.2f, 0.9f});
    box.half_extents = math::vec3{40.0f, 10.0f, 15.0f};
    box.falloff = 25.0f;
    box.scale = 0.2f;
    box.turn = 70.0f;
    wind_zone ball;
    ball.radius = 30.0f;
    ball.falloff = 40.0f;
    ball.scale = 1.8f;
    ball.turn = -35.0f;

    // Near the world's origin and far from it, in a render space whose
    // origin lies elsewhere, an hour in.
    for (const math::dvec3& around :
         {math::dvec3{0.0, 0.0, 0.0}, math::dvec3{123456.0, -654321.0, 40.0}, math::dvec3{-4.0e6, 9.0e6, 0.0}})
    {
        field.zones = {box, ball};
        field.zones[0].center = around + math::dvec3{20.0, 30.0, 10.0};
        field.zones[1].center = around + math::dvec3{-60.0, -20.0, 0.0};
        for (const math::dvec3& offset : {math::dvec3{}, math::dvec3{800.0, -300.0, 12.0}})
        {
            const math::dvec3 origin = around + offset;
            float furthest = 0.0f;
            float strongest = 0.0f;
            for (const place& at : places(around))
            {
                const double time = at.time + 3600.0;
                const wind_block block = pack_wind_block(field, time, origin, math::vec3{});
                const math::vec3 shader = sample_wind_block(block, math::vec3{at.position - origin});
                const math::vec3 cpu = wind_at(field, at.position, time);
                furthest = std::max(furthest, distance_between(shader, cpu));
                strongest = std::max(strongest, math::length(cpu));
            }
            // A few thousandths of a metre a second at 10 and more: the
            // precision of a float over the reach of a frame.
            CHECK(furthest < 0.02f);
            CHECK(strongest > 5.0f);
        }
    }
}

TEST_CASE("wind: the gusts are the same for a seed and others for another")
{
    wind_settings settings;
    settings.gust_strength = 1.0f;
    settings.gust_turn = 30.0f;
    settings.seed = 5;
    const wind_field first = blowing(settings);
    const wind_field again = blowing(settings);
    settings.seed = 6;
    const wind_field other = blowing(settings);

    bool differs = false;
    for (const place& at : places(math::dvec3{}))
    {
        const math::vec3 wind = wind_at(first, at.position, at.time);
        CHECK(wind == wind_at(again, at.position, at.time));
        differs = differs || distance_between(wind, wind_at(other, at.position, at.time)) > 0.5f;
    }
    CHECK(differs);
}

TEST_CASE("wind: the gusts stay within their strength and turn and average to the wind's speed")
{
    wind_settings settings = steady(10.0f);
    settings.gust_strength = 0.5f;
    settings.gust_turn = 20.0f;
    settings.gust_size = 10.0f;
    const wind_field field = blowing(settings);

    double sum = 0.0;
    float slowest = 1000.0f;
    float fastest = 0.0f;
    float widest = 0.0f;
    int count = 0;
    for (int x = 0; x < 100; ++x)
    {
        for (int y = 0; y < 100; ++y)
        {
            const math::vec3 wind =
                wind_at(field, math::dvec3{static_cast<double>(x) * 7.3, static_cast<double>(y) * 7.3, 10.0}, 0.0);
            const float speed = math::length(wind);
            sum += static_cast<double>(speed);
            slowest = std::min(slowest, speed);
            fastest = std::max(fastest, speed);
            widest = std::max(widest, std::fabs(std::atan2(wind.y, wind.x)) * 180.0f / math::pi);
            ++count;
        }
    }
    CHECK(slowest >= 5.0f);
    CHECK(slowest < 7.0f);
    CHECK(fastest <= 15.0f);
    CHECK(fastest > 13.0f);
    CHECK(widest <= 20.0f + 1.0e-3f);
    CHECK(widest > 12.0f);
    CHECK(sum / static_cast<double>(count) == doctest::Approx(10.0).epsilon(0.03));
}

TEST_CASE("wind: the gusts travel with the wind and change smoothly")
{
    wind_settings settings = steady(6.0f);
    settings.gust_strength = 1.0f;
    settings.gust_size = 20.0f;
    const wind_field field = blowing(settings);

    // A frame's step changes the wind at a point by little.
    math::vec3 last = wind_at(field, math::dvec3{5.0, 9.0, 10.0}, 0.0);
    float largest = 0.0f;
    float whole = 0.0f;
    for (int frame = 1; frame <= 1200; ++frame)
    {
        const math::vec3 now = wind_at(field, math::dvec3{5.0, 9.0, 10.0}, static_cast<double>(frame) / 60.0);
        largest = std::max(largest, distance_between(now, last));
        whole = std::max(whole, distance_between(now, wind_at(field, math::dvec3{5.0, 9.0, 10.0}, 0.0)));
        last = now;
    }
    CHECK(largest < 0.25f);
    CHECK(whole > 1.5f);

    // Seen by one who drifts with them they change more slowly than at a
    // fixed point.
    double drifting = 0.0;
    double standing = 0.0;
    for (int i = 0; i < 400; ++i)
    {
        const math::dvec3 from{static_cast<double>(i) * 13.7, static_cast<double>(i) * 3.1, 10.0};
        const math::vec3 before = wind_at(field, from, 0.0);
        standing += static_cast<double>(distance_between(before, wind_at(field, from, 1.0)));
        drifting += static_cast<double>(distance_between(before, wind_at(field, from + field.drift(1.0), 1.0)));
    }
    CHECK(drifting < 0.6 * standing);
}

TEST_CASE("wind: a change of the settings leaves the gusts where they are")
{
    wind_settings settings = steady(20.0f);
    settings.gust_strength = 1.0f;
    settings.gust_turn = 25.0f;
    wind_field field = blowing(settings);
    const math::dvec3 point{40.0, -12.0, 10.0};
    const double now = 500.0;
    const math::vec3 before = wind_at(field, point, now);
    const math::dvec3 carried = field.drift(now);

    // Turned a quarter: the same gust, blowing the other way.
    settings.direction = math::vec2{0.0f, 1.0f};
    field.set(settings, now);
    const math::vec3 turned = wind_at(field, point, now);
    CHECK(turned.x == doctest::Approx(-before.y).epsilon(1.0e-4));
    CHECK(turned.y == doctest::Approx(before.x).epsilon(1.0e-4));
    CHECK(field.drift(now) == carried);
    CHECK(field.drift(now + 1.0).y == doctest::Approx(carried.y + 20.0));

    // The same settings again change nothing.
    const math::vec3 later = wind_at(field, point, now + 3.0);
    field.set(settings, now + 3.0);
    CHECK(wind_at(field, point, now + 3.0) == later);
}

TEST_CASE("wind: a wind that starts late has the gusts of one that blew from the start")
{
    wind_settings settings;
    const wind_field early = blowing(settings);
    wind_field late;
    late.set(settings, 90.0);
    CHECK(wind_at(late, math::dvec3{7.0, 8.0, 9.0}, 100.0) == wind_at(early, math::dvec3{7.0, 8.0, 9.0}, 100.0));

    settings.speed = 9.0f;
    late.stop();
    late.set(settings, 120.0);
    CHECK(wind_at(late, math::dvec3{7.0, 8.0, 9.0}, 130.0) ==
          wind_at(blowing(settings), math::dvec3{7.0, 8.0, 9.0}, 130.0));
}

TEST_CASE("wind: the speed follows the power law over the height above the ground")
{
    wind_settings settings = steady(10.0f);
    settings.height_exponent = 0.25f;
    settings.ground_height = 50.0f;
    const wind_field field = blowing(settings);
    const auto speed_at = [&field](double height)
    { return math::length(wind_at(field, math::dvec3{1.0, 2.0, 50.0 + height}, 3.0)); };

    CHECK(speed_at(10.0) == doctest::Approx(10.0f));
    CHECK(speed_at(2.0) == doctest::Approx(10.0f * std::pow(0.2f, 0.25f)));
    CHECK(speed_at(160.0) == doctest::Approx(20.0f));
    // As a metre up below that, under the ground too, and as a kilometre up above.
    CHECK(speed_at(0.1) == doctest::Approx(speed_at(1.0)));
    CHECK(speed_at(-20.0) == doctest::Approx(speed_at(1.0)));
    CHECK(speed_at(5000.0) == doctest::Approx(speed_at(1000.0)));

    // The mean wind the clouds go by is the same law without the gusts.
    settings.gust_strength = 1.0f;
    const math::vec2 high = mean_wind(blowing(settings), 160.0f);
    CHECK(high.x == doctest::Approx(20.0f));
    CHECK(high.y == 0.0f);
}

TEST_CASE("wind: a sphere zone scales and turns the wind and eases out over its falloff")
{
    wind_field field = blowing(steady(10.0f));
    wind_zone zone;
    zone.center = math::dvec3{100.0, 0.0, 5.0};
    zone.radius = 8.0f;
    zone.falloff = 4.0f;
    zone.scale = 0.5f;
    zone.turn = 90.0f;
    field.zones.push_back(zone);
    const auto at = [&field](double from_center)
    { return wind_at(field, math::dvec3{100.0 + from_center, 0.0, 5.0}, 0.0); };

    // Inside it, to its surface: half as fast, a quarter turned.
    for (const double inside : {0.0, 5.0, 7.99})
    {
        CHECK(at(inside).x == doctest::Approx(0.0f).epsilon(1.0e-4));
        CHECK(at(inside).y == doctest::Approx(5.0f));
    }
    // Halfway out it counts half, a quarter out 27/32, by the smooth step.
    CHECK(math::length(at(10.0)) == doctest::Approx(7.5f));
    CHECK(at(10.0).x == doctest::Approx(7.5f * std::cos(math::pi / 4.0f)));
    CHECK(math::length(at(9.0)) == doctest::Approx(10.0f * (1.0f - 0.5f * 27.0f / 32.0f)));
    // Beyond its falloff the wind is the scene's.
    CHECK(at(12.0) == math::vec3{10.0f, 0.0f, 0.0f});
    CHECK(at(-50.0) == math::vec3{10.0f, 0.0f, 0.0f});

    // Without a falloff it ends at its surface.
    field.zones[0].falloff = 0.0f;
    CHECK(math::length(at(7.99)) == doctest::Approx(5.0f));
    CHECK(at(8.01) == math::vec3{10.0f, 0.0f, 0.0f});
}

TEST_CASE("wind: a box zone follows its turn and its extents")
{
    wind_field field = blowing(steady(10.0f));
    wind_zone zone;
    zone.half_extents = math::vec3{10.0f, 2.0f, 3.0f};
    // A quarter turn about the up axis: its long side runs along Y.
    zone.rotation = math::quat_from_euler(math::vec3{0.0f, 0.0f, math::pi / 2.0f});
    zone.falloff = 2.0f;
    zone.scale = 0.0f;
    field.zones.push_back(zone);
    const auto speed_at = [&field](double x, double y, double z)
    { return math::length(wind_at(field, math::dvec3{x, y, z}, 0.0)); };

    CHECK(speed_at(0.0, 9.9, 0.0) == doctest::Approx(0.0f));
    CHECK(speed_at(1.9, 0.0, 2.9) == doctest::Approx(0.0f));
    CHECK(speed_at(0.0, 11.0, 0.0) == doctest::Approx(5.0f));
    CHECK(speed_at(3.0, 0.0, 0.0) == doctest::Approx(5.0f));
    CHECK(speed_at(9.0, 0.0, 0.0) == doctest::Approx(10.0f));
    CHECK(speed_at(0.0, 0.0, 5.1) == doctest::Approx(10.0f));
}

TEST_CASE("wind: zones that overlap multiply their scales and add their turns, in any order")
{
    wind_field field = blowing(steady(10.0f));
    wind_zone wide;
    wide.radius = 50.0f;
    wide.falloff = 1.0f;
    wide.scale = 0.5f;
    wide.turn = 30.0f;
    wind_zone narrow;
    narrow.center = math::dvec3{10.0, 0.0, 0.0};
    narrow.radius = 5.0f;
    narrow.falloff = 1.0f;
    narrow.scale = 3.0f;
    narrow.turn = 60.0f;

    field.zones = {wide, narrow};
    const math::vec3 both = wind_at(field, math::dvec3{10.0, 0.0, 0.0}, 0.0);
    CHECK(both.x == doctest::Approx(0.0f).epsilon(1.0e-4));
    CHECK(both.y == doctest::Approx(15.0f));
    field.zones = {narrow, wide};
    CHECK(distance_between(both, wind_at(field, math::dvec3{10.0, 0.0, 0.0}, 0.0)) < 1.0e-5f);
}

TEST_CASE("wind: a block holds the zones nearest to the camera")
{
    wind_field field = blowing(steady(10.0f));
    // A row of zones 100 metres apart, twice as many as a block holds.
    for (std::size_t i = 0; i < 2 * wind_block_zones; ++i)
    {
        wind_zone zone;
        zone.center = math::dvec3{100.0 * static_cast<double>(i), 0.0, 0.0};
        zone.radius = 10.0f;
        zone.scale = 0.0f;
        field.zones.push_back(zone);
    }
    const math::dvec3 origin{500.0, 0.0, 0.0};
    const wind_block block = pack_wind_block(field, 0.0, origin, math::vec3{1000.0f, 0.0f, 0.0f});
    CHECK(block.state.y == static_cast<float>(wind_block_zones));
    // The camera stands at 1500 metres, on the last zone.
    CHECK(sample_wind_block(block, math::vec3{1000.0f, 0.0f, 0.0f}) == math::vec3{});
    CHECK(sample_wind_block(block, math::vec3{300.0f, 0.0f, 0.0f}) == math::vec3{});
    CHECK(math::length(sample_wind_block(block, math::vec3{-500.0f, 0.0f, 0.0f})) == doctest::Approx(10.0f));
    // The CPU takes every one.
    CHECK(wind_at(field, math::dvec3{0.0, 0.0, 0.0}, 0.0) == math::vec3{});
}

TEST_CASE("wind: settings out of range are held to it")
{
    wind_settings settings;
    settings.direction = math::vec2{0.0f, 0.0f};
    settings.speed = -4.0f;
    settings.gust_strength = 7.0f;
    settings.gust_size = 0.0f;
    settings.gust_turn = std::nanf("");
    settings.height_exponent = -1.0f;
    settings.ground_height = std::nanf("");
    const wind_field field = blowing(settings);
    CHECK(field.settings().direction == math::vec2{1.0f, 0.0f});
    CHECK(field.settings().speed == 0.0f);
    CHECK(field.settings().gust_strength == 1.0f);
    CHECK(field.settings().gust_size == 1.0f);
    CHECK(field.settings().gust_turn == 0.0f);
    CHECK(field.settings().height_exponent == 0.0f);
    CHECK(field.settings().ground_height == 0.0f);
    CHECK(math::length(wind_at(field, math::dvec3{1.0, 2.0, 3.0}, 4.0)) == 0.0f);
}

TEST_CASE("wind: the level runs from calm to a gale")
{
    CHECK(rendering_engine::wind_level(math::vec3{}) == 0.0f);
    CHECK(rendering_engine::wind_level(math::vec3{6.0f, 8.0f, 0.0f}) == doctest::Approx(0.5f));
    CHECK(rendering_engine::wind_level(math::vec3{0.0f, -60.0f, 0.0f}) == 1.0f);
}
