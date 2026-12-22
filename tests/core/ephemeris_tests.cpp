// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The expected values are the United States Naval Observatory's, from its Astronomical Applications API
// (https://aa.usno.navy.mil/data/api, version 4.0.1), all in UTC:
// - rises, transits and sets, to the minute: "Complete Sun and Moon Data for One Day" (rstt/oneday);
// - altitudes, azimuths and the moon's parallax: "Celestial Navigation Data" (celnav), whose altitudes are
//   seen from the Earth's centre, without refraction;
// - the moon's phases, to the minute: "Phases of the Moon" (moon/phases/year);
// - the lit fraction of the moon: "Fraction of the Moon Illuminated, 2024 at Midnight Universal Time".

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

#include <core/ephemeris.hpp>
#include <core/math/math.hpp>

namespace
{
    constexpr core::geographic_place everest{27.9881, 86.9250};
    constexpr core::geographic_place sydney{-33.8688, 151.2093};
    constexpr core::geographic_place greenwich{51.4779, 0.0};
    constexpr core::geographic_place longyearbyen{78.2232, 15.6267};
    constexpr core::geographic_place mcmurdo{-77.85, 166.67};

    constexpr double minute = 60.0;

    double at(const core::calendar_date& date, int hours, int minutes)
    {
        return core::unix_time_of(date) + hours * 3600.0 + minutes * minute;
    }

    // Degrees between two azimuths, the short way round.
    double azimuth_apart(double a, double b)
    {
        return std::abs(std::remainder(a - b, 360.0));
    }

    // The first time from @p begin, within a day, at which @p value goes from negative to positive.
    template<typename Value>
    std::optional<double> first_rise(double begin, Value value)
    {
        constexpr int minutes_per_day = 24 * 60;
        for (int minutes = 0; minutes < minutes_per_day; ++minutes)
        {
            const double time = begin + minutes * minute;
            if (value(time) < 0.0 && value(time + minute) >= 0.0)
            {
                double below = time;
                double above = time + minute;
                while (above - below > 0.1)
                {
                    const double middle = 0.5 * (below + above);
                    (value(middle) < 0.0 ? below : above) = middle;
                }
                return above;
            }
        }
        return std::nullopt;
    }

    std::optional<double> sunrise(const core::calendar_date& date, const core::geographic_place& place)
    {
        return first_rise(core::unix_time_of(date),
                          [&](double time)
                          { return core::sun_position_at(time, place).altitude - core::sunrise_altitude; });
    }

    std::optional<double> sunset(const core::calendar_date& date, const core::geographic_place& place)
    {
        return first_rise(core::unix_time_of(date),
                          [&](double time)
                          { return core::sunrise_altitude - core::sun_position_at(time, place).altitude; });
    }

    // The sun crosses the meridian westward at noon.
    std::optional<double> solar_noon(const core::calendar_date& date, const core::geographic_place& place)
    {
        return first_rise(core::unix_time_of(date),
                          [&](double time)
                          { return -static_cast<double>(core::sun_position_at(time, place).direction.x); });
    }

    struct published_event
    {
        int hours;
        int minutes;
        double altitude;
        double azimuth;
    };

    struct published_day
    {
        const char* name;
        core::geographic_place place;
        core::calendar_date date;
        published_event rise;
        published_event noon;
        published_event set;
    };

    constexpr std::array<published_day, 7> published_days = {{
        {"Everest, June",
         everest,
         {2024, 6, 21},
         {23, 17, -0.797093, 62.754579},
         {6, 14, 85.44943, 179.507885},
         {13, 12, -0.882808, 297.300338}},
        {"Everest, December",
         everest,
         {2024, 12, 21},
         {0, 59, -0.917574, 116.230395},
         {6, 10, 38.573453, 179.861913},
         {11, 22, -0.92935, 243.775949}},
        {"Sydney, June",
         sydney,
         {2024, 6, 20},
         {21, 0, -0.843628, 62.016622},
         {1, 57, 32.695064, 359.939495},
         {6, 54, -0.884637, 297.951106}},
        {"Sydney, December",
         sydney,
         {2024, 12, 21},
         {18, 41, -0.894934, 119.313091},
         {1, 53, 79.569067, 0.310218},
         {9, 6, -0.896985, 240.68458}},
        {"Greenwich, March",
         greenwich,
         {2025, 3, 20},
         {6, 2, -0.88474, 88.967796},
         {12, 7, 38.572807, 179.885174},
         {18, 13, -0.771705, 271.212322}},
        {"West of the date line, September",
         {-16.8, 179.99},
         {2024, 9, 22},
         {17, 49, -0.80924, 90.330421},
         {23, 52, 73.380221, 0.342767},
         {5, 56, -0.832336, 269.863867}},
        {"East of the date line, September",
         {-16.8, -179.99},
         {2024, 9, 22},
         {17, 49, -0.790094, 90.324639},
         {23, 52, 73.380324, 0.272843},
         {5, 56, -0.851482, 269.858085}},
    }};
} // namespace

TEST_CASE("ephemeris: the sun rises, crosses the meridian and sets within two minutes of the published times")
{
    for (const published_day& day : published_days)
    {
        CAPTURE(day.name);
        const std::optional<double> rise = sunrise(day.date, day.place);
        const std::optional<double> noon = solar_noon(day.date, day.place);
        const std::optional<double> set = sunset(day.date, day.place);
        REQUIRE(rise);
        REQUIRE(noon);
        REQUIRE(set);
        CHECK(std::abs(*rise - at(day.date, day.rise.hours, day.rise.minutes)) < 2.0 * minute);
        CHECK(std::abs(*noon - at(day.date, day.noon.hours, day.noon.minutes)) < 2.0 * minute);
        CHECK(std::abs(*set - at(day.date, day.set.hours, day.set.minutes)) < 2.0 * minute);
    }
}

TEST_CASE("ephemeris: the sun stands within half a degree of the published azimuth and altitude")
{
    for (const published_day& day : published_days)
    {
        for (const published_event& event : {day.rise, day.noon, day.set})
        {
            CAPTURE(day.name);
            CAPTURE(event.hours);
            const core::sky_position sun = core::sun_position_at(at(day.date, event.hours, event.minutes), day.place);
            CHECK(azimuth_apart(sun.azimuth, event.azimuth) < 0.5);
            CHECK(std::abs(sun.altitude - event.altitude) < 0.05);
        }
    }
}

TEST_CASE("ephemeris: a direction points east at an azimuth of 90, north at 0 and up at the zenith")
{
    const core::sky_position rise = core::sun_position_at(at({2025, 3, 20}, 6, 2), greenwich);
    CHECK(rise.direction.x > 0.99f);
    const core::sky_position set = core::sun_position_at(at({2025, 3, 20}, 18, 13), greenwich);
    CHECK(set.direction.x < -0.99f);
    // The sun stands north of Sydney at noon and south of Greenwich.
    CHECK(core::sun_position_at(at({2024, 6, 20}, 1, 57), sydney).direction.y > 0.8f);
    CHECK(core::sun_position_at(at({2025, 3, 20}, 12, 7), greenwich).direction.y < -0.7f);
    CHECK(core::sun_position_at(at({2024, 6, 21}, 6, 14), everest).direction.z > 0.99f);

    for (const core::sky_position& sun : {rise, set})
    {
        const double altitude = sun.altitude * std::acos(-1.0) / 180.0;
        const double azimuth = sun.azimuth * std::acos(-1.0) / 180.0;
        CHECK(core::math::length(sun.direction) == doctest::Approx(1.0));
        CHECK(sun.direction.x == doctest::Approx(std::cos(altitude) * std::sin(azimuth)));
        CHECK(sun.direction.y == doctest::Approx(std::cos(altitude) * std::cos(azimuth)));
        CHECK(sun.direction.z == doctest::Approx(std::sin(altitude)));
    }
}

TEST_CASE("ephemeris: the sun neither rises nor sets through the polar day and the polar night")
{
    const core::calendar_date june{2024, 6, 21};
    const core::calendar_date december{2024, 12, 21};

    // Published as continuously above the horizon and continuously below it.
    for (const auto& [place, day, night] :
         {std::tuple{longyearbyen, june, december}, std::tuple{mcmurdo, december, june}})
    {
        CAPTURE(place.latitude);
        CHECK_FALSE(sunrise(day, place));
        CHECK_FALSE(sunset(day, place));
        CHECK(core::sun_position_at(core::unix_time_of(day), place).altitude > 0.0);
        CHECK_FALSE(sunrise(night, place));
        CHECK_FALSE(sunset(night, place));
        CHECK(core::sun_position_at(core::unix_time_of(night), place).altitude < 0.0);
    }

    // The highest and the lowest the sun stands in the polar day, at its transits.
    const core::sky_position north_noon = core::sun_position_at(at(june, 10, 59), longyearbyen);
    CHECK(std::abs(north_noon.altitude - 35.2138) < 0.05);
    CHECK(azimuth_apart(north_noon.azimuth, 179.885972) < 0.5);
    const core::sky_position north_midnight = core::sun_position_at(at(june, 23, 0), longyearbyen);
    CHECK(std::abs(north_midnight.altitude - 11.657348) < 0.05);
    CHECK(azimuth_apart(north_midnight.azimuth, 0.113797) < 0.5);
    const core::sky_position south_noon = core::sun_position_at(at(december, 0, 51), mcmurdo);
    CHECK(std::abs(south_noon.altitude - 35.587871) < 0.05);
    CHECK(azimuth_apart(south_noon.azimuth, 0.107376) < 0.5);
    const core::sky_position south_midnight = core::sun_position_at(at(december, 12, 52), mcmurdo);
    CHECK(std::abs(south_midnight.altitude - 11.288332) < 0.05);
    CHECK(azimuth_apart(south_midnight.azimuth, 179.913299) < 0.5);
}

TEST_CASE("ephemeris: a longitude names the same place whichever way round the Earth it is given")
{
    const double time = at({2024, 9, 22}, 21, 30);
    for (const auto& [east, west] : {std::pair{180.0, -180.0}, std::pair{190.0, -170.0}, std::pair{0.0, 360.0}})
    {
        const core::sky_position sun_east = core::sun_position_at(time, {-16.8, east});
        const core::sky_position sun_west = core::sun_position_at(time, {-16.8, west});
        CHECK(core::math::length(sun_east.direction - sun_west.direction) < 1e-6f);
        const core::moon_position moon_east = core::moon_position_at(time, {-16.8, east});
        const core::moon_position moon_west = core::moon_position_at(time, {-16.8, west});
        CHECK(core::math::length(moon_east.sky.direction - moon_west.sky.direction) < 1e-6f);
    }
}

TEST_CASE("ephemeris: the moon stands within a tenth of a degree of its published position")
{
    struct published_moon
    {
        const char* name;
        core::geographic_place place;
        core::calendar_date date;
        int hours;
        int minutes;
        double altitude; // From the Earth's centre.
        double parallax; // How much lower it stands seen from the place.
        double azimuth;
        double lit_percent;
    };
    constexpr std::array<published_moon, 11> moons = {{
        {"Everest, evening", everest, {2024, 6, 21}, 14, 0, 11.703446, 0.939041, 130.934544, 100.0},
        {"Everest, transit", everest, {2024, 6, 21}, 17, 57, 33.765835, 0.802227, 179.89503, 100.0},
        {"Sydney", sydney, {2024, 12, 21}, 16, 0, 30.476169, 0.792164, 56.280559, 62.0},
        {"Greenwich, 1900", greenwich, {1900, 1, 10}, 18, 0, 51.89734, 0.592571, 133.478973, 76.0},
        {"Greenwich, 1995", greenwich, {1995, 10, 5}, 22, 0, 33.487448, 0.811146, 186.798254, 91.0},
        {"Greenwich, 2024", greenwich, {2024, 1, 18}, 18, 0, 52.98084, 0.587702, 171.720146, 57.0},
        {"Greenwich, 2025", greenwich, {2025, 3, 20}, 4, 12, 12.816272, 0.885498, 180.010501, 72.0},
        {"Greenwich, 2030", greenwich, {2030, 8, 10}, 21, 0, 17.728854, 0.950031, 169.598534, 91.0},
        {"Greenwich, 2050", greenwich, {2050, 10, 6}, 6, 0, 54.895312, 0.549748, 212.375622, 65.0},
        {"The date line", {-16.8, -179.99}, {2024, 9, 22}, 14, 0, 40.646826, 0.755349, 33.065972, 73.0},
        {"Longyearbyen", longyearbyen, {2024, 12, 21}, 3, 47, 21.204155, 0.857422, 180.024636, 67.0},
    }};
    for (const published_moon& expected : moons)
    {
        CAPTURE(expected.name);
        const core::moon_position moon =
            core::moon_position_at(at(expected.date, expected.hours, expected.minutes), expected.place);
        CHECK(std::abs(moon.sky.altitude - (expected.altitude - expected.parallax)) < 0.1);
        CHECK(azimuth_apart(moon.sky.azimuth, expected.azimuth) < 0.1);
        // Published to the whole percent.
        CHECK(std::abs(100.0 * moon.illuminated_fraction - expected.lit_percent) < 0.6);
        CHECK(moon.distance > 356000.0);
        CHECK(moon.distance < 407000.0);
    }
}

TEST_CASE("ephemeris: the moon's phase matches the published dates of a year")
{
    struct published_phase
    {
        int month;
        int day;
        int hours;
        int minutes;
        double phase;
    };
    constexpr double new_moon = 0.0;
    constexpr double first_quarter = 0.25;
    constexpr double full_moon = 0.5;
    constexpr double last_quarter = 0.75;
    constexpr std::array<published_phase, 50> phases = {{
        {1, 4, 3, 30, last_quarter},    {1, 11, 11, 57, new_moon},      {1, 18, 3, 52, first_quarter},
        {1, 25, 17, 54, full_moon},     {2, 2, 23, 18, last_quarter},   {2, 9, 22, 59, new_moon},
        {2, 16, 15, 1, first_quarter},  {2, 24, 12, 30, full_moon},     {3, 3, 15, 23, last_quarter},
        {3, 10, 9, 0, new_moon},        {3, 17, 4, 11, first_quarter},  {3, 25, 7, 0, full_moon},
        {4, 2, 3, 15, last_quarter},    {4, 8, 18, 21, new_moon},       {4, 15, 19, 13, first_quarter},
        {4, 23, 23, 49, full_moon},     {5, 1, 11, 27, last_quarter},   {5, 8, 3, 22, new_moon},
        {5, 15, 11, 48, first_quarter}, {5, 23, 13, 53, full_moon},     {5, 30, 17, 13, last_quarter},
        {6, 6, 12, 38, new_moon},       {6, 14, 5, 18, first_quarter},  {6, 22, 1, 8, full_moon},
        {6, 28, 21, 53, last_quarter},  {7, 5, 22, 57, new_moon},       {7, 13, 22, 49, first_quarter},
        {7, 21, 10, 17, full_moon},     {7, 28, 2, 51, last_quarter},   {8, 4, 11, 13, new_moon},
        {8, 12, 15, 19, first_quarter}, {8, 19, 18, 26, full_moon},     {8, 26, 9, 26, last_quarter},
        {9, 3, 1, 55, new_moon},        {9, 11, 6, 5, first_quarter},   {9, 18, 2, 34, full_moon},
        {9, 24, 18, 50, last_quarter},  {10, 2, 18, 49, new_moon},      {10, 10, 18, 55, first_quarter},
        {10, 17, 11, 26, full_moon},    {10, 24, 8, 3, last_quarter},   {11, 1, 12, 47, new_moon},
        {11, 9, 5, 55, first_quarter},  {11, 15, 21, 28, full_moon},    {11, 23, 1, 28, last_quarter},
        {12, 1, 6, 21, new_moon},       {12, 8, 15, 26, first_quarter}, {12, 15, 9, 2, full_moon},
        {12, 22, 22, 18, last_quarter}, {12, 30, 22, 27, new_moon},
    }};
    // Half an hour of the lunar month.
    constexpr double tolerance = 0.5 / (24.0 * 29.53);
    for (const published_phase& expected : phases)
    {
        CAPTURE(expected.month);
        CAPTURE(expected.day);
        const core::moon_position moon = core::moon_position_at(
            at({2024, expected.month, expected.day}, expected.hours, expected.minutes), greenwich);
        CHECK(std::abs(std::remainder(moon.phase - expected.phase, 1.0)) < tolerance);
        CHECK(moon.phase >= 0.0);
        CHECK(moon.phase < 1.0);
    }
}

TEST_CASE("ephemeris: the lit part of the moon matches the published fractions")
{
    // At midnight on the 1st, 8th, 15th and 22nd of each month of 2024, to a hundredth.
    constexpr std::array<std::array<double, 4>, 12> fractions = {{
        {0.78, 0.15, 0.17, 0.87},
        {0.69, 0.06, 0.33, 0.94},
        {0.75, 0.09, 0.28, 0.91},
        {0.62, 0.01, 0.42, 0.96},
        {0.55, 0.00, 0.45, 0.97},
        {0.36, 0.03, 0.57, 1.00},
        {0.27, 0.05, 0.60, 0.99},
        {0.12, 0.11, 0.73, 0.93},
        {0.04, 0.20, 0.86, 0.79},
        {0.03, 0.23, 0.91, 0.74},
        {0.00, 0.37, 0.99, 0.60},
        {0.00, 0.43, 1.00, 0.59},
    }};
    for (std::size_t month = 0; month < fractions.size(); ++month)
    {
        for (std::size_t week = 0; week < fractions[month].size(); ++week)
        {
            const core::calendar_date date{
                2024, static_cast<std::int32_t>(month) + 1, static_cast<std::int32_t>(week) * 7 + 1};
            CAPTURE(core::to_string(date));
            const core::moon_position moon = core::moon_position_at(core::unix_time_of(date), greenwich);
            CHECK(std::abs(moon.illuminated_fraction - fractions[month][week]) < 0.006);
        }
    }
}

TEST_CASE("ephemeris: a date reads and writes as ISO 8601, and an invalid one is refused")
{
    CHECK(core::parse_date("2024-02-29") == core::calendar_date{2024, 2, 29});
    CHECK(core::parse_date("0001-01-01") == core::calendar_date{1, 1, 1});
    CHECK(core::to_string({2024, 6, 21}) == "2024-06-21");
    CHECK(core::to_string({476, 9, 4}) == "0476-09-04");

    for (const char* text : {"",
                             "2023-02-29",
                             "1900-02-29",
                             "2024-13-01",
                             "2024-00-10",
                             "2024-04-31",
                             "2024-04-00",
                             "0000-01-01",
                             "2024-6-21",
                             "2024/06/21",
                             "2024-06-21T00:00",
                             "20x4-06-21",
                             "-024-06-21",
                             "2024-+6-21"})
    {
        CAPTURE(text);
        CHECK_FALSE(core::parse_date(text));
    }
    CHECK_FALSE(core::is_valid({10000, 1, 1}));
    // A month and a day whose low byte would be valid.
    CHECK_FALSE(core::is_valid({2024, 257, 1}));
    CHECK_FALSE(core::is_valid({2024, 1, 257}));
}

TEST_CASE("ephemeris: Unix time and the calendar agree in both directions")
{
    CHECK(core::unix_time_of({1970, 1, 1}) == 0.0);
    CHECK(core::unix_time_of({1969, 12, 31}) == -86400.0);
    // The Unix time POSIX gives as an example of the format, 2001-09-09T01:46:40Z.
    CHECK(core::date_of(1e9) == core::calendar_date{2001, 9, 9});
    CHECK(core::seconds_of_day(1e9) == 6400.0);

    for (const core::calendar_date& date : {core::calendar_date{1, 1, 1},
                                            core::calendar_date{1900, 3, 1},
                                            core::calendar_date{1969, 12, 31},
                                            core::calendar_date{2024, 2, 29},
                                            core::calendar_date{9999, 12, 31}})
    {
        const double midnight = core::unix_time_of(date);
        CHECK(core::date_of(midnight) == date);
        CHECK(core::date_of(midnight + 86399.0) == date);
        CHECK(core::seconds_of_day(midnight) == 0.0);
        CHECK(core::seconds_of_day(midnight + 86399.0) == 86399.0);
    }

    CHECK(core::unix_time_of({1, 1, 1}) == core::first_unix_time);
    CHECK(core::unix_time_of({9999, 12, 31}) + 86399.0 == core::last_unix_time);
    // Beyond the calendar's ends, and for no time at all.
    CHECK(core::date_of(1e300) == core::calendar_date{9999, 12, 31});
    CHECK(core::date_of(-1e300) == core::calendar_date{1, 1, 1});
    CHECK(core::date_of(std::nan("")) == core::calendar_date{1, 1, 1});
}
