// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ephemeris.hpp
 * @brief Where the sun and the moon stand in the sky, from a date, a time
 *        and a place on the Earth, and how much of the moon is lit.
 *
 * Low-precision series: the sun's from the NOAA Solar Calculator, the moon's
 * the leading terms of ELP-2000/82 as Meeus gives them (Astronomical
 * Algorithms, chapter 47). Between 1900 and 2050 the sun holds to about a
 * hundredth of a degree and the moon to a few; both drift slowly outside it.
 *
 * Times are UTC, as seconds since 1970-01-01T00:00:00 without leap seconds
 * (Unix time), in a double: it resolves below a microsecond over the range.
 * UTC stands in for both UT1 and terrestrial time, which moves the sun by
 * less than 0.005 degrees and the moon by less than 0.02.
 *
 * Places are in degrees, north and east positive. Directions are in the
 * engine's frame with +X east, +Y north and +Z up.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    /** @brief A day of the Gregorian calendar; years 1 to 9999. */
    struct calendar_date
    {
        std::int32_t year{1970};
        std::int32_t month{1}; /**< 1 to 12. */
        std::int32_t day{1};   /**< 1 to the month's last day. */

        friend bool operator==(const calendar_date&, const calendar_date&) = default;
    };

    /** @brief The seconds of a UTC day. */
    inline constexpr double seconds_per_day = 86400.0;

    /** @brief The Unix time of the calendar's first second, 0001-01-01T00:00:00. */
    inline constexpr double first_unix_time = -62135596800.0;

    /** @brief The Unix time of the calendar's last second, 9999-12-31T23:59:59. */
    inline constexpr double last_unix_time = 253402300799.0;

    /** @brief Whether @p date is a day of the calendar, in years 1 to 9999. */
    ALPHA_API bool is_valid(const calendar_date& date) noexcept;

    /** @brief The Unix time at which the valid @p date begins, in UTC. */
    ALPHA_API double unix_time_of(const calendar_date& date) noexcept;

    /** @brief The UTC day @p unix_time falls on; the calendar's first or last one beyond its ends. */
    ALPHA_API calendar_date date_of(double unix_time) noexcept;

    /** @brief The seconds since midnight UTC at @p unix_time, from 0 to below @ref seconds_per_day. */
    ALPHA_API double seconds_of_day(double unix_time) noexcept;

    /** @brief @p text, an ISO 8601 date (@c "2024-06-21"), or nothing when it is not a valid one. */
    ALPHA_API std::optional<calendar_date> parse_date(std::string_view text) noexcept;

    /** @brief @p date as an ISO 8601 date (@c "2024-06-21"). */
    ALPHA_API std::string to_string(const calendar_date& date);

    /** @brief A place on the Earth. */
    struct geographic_place
    {
        double latitude{0.0};  /**< Degrees, -90 to 90, north positive. */
        double longitude{0.0}; /**< Degrees, east positive; any turn, so 190 is -170. */
    };

    /**
     * @brief Where a body's centre stands in the sky of a place.
     *
     * Geometric: the air's refraction, which lifts a body on the horizon by
     * about half a degree, is left out. The sun's upper edge appears on the
     * horizon with its centre at @ref sunrise_altitude.
     */
    struct sky_position
    {
        math::vec3 direction{0.0f, 0.0f, 1.0f}; /**< The unit vector to the body: +X east, +Y north, +Z up. */
        double altitude{90.0};                  /**< Degrees above the horizon, negative below. */
        double azimuth{0.0};                    /**< Degrees clockwise from north (east is 90), 0 to below 360. */
    };

    /**
     * @brief The altitude of the sun's centre at which it is published to rise and set, in degrees: its
     *        radius of 16 minutes of arc and 34 of refraction below the horizon.
     */
    inline constexpr double sunrise_altitude = -50.0 / 60.0;

    /** @brief The moon in the sky of a place, and how the sun lights it. */
    struct moon_position
    {
        sky_position sky;          /**< Seen from the place itself: the moon is near enough for that to matter. */
        double distance{384400.0}; /**< Kilometres from the Earth's centre. */
        double phase{0.0};         /**< Of the lunar month: 0 new, 0.25 first quarter, 0.5 full, 0.75 last
                                        quarter, up to but not including 1. */
        double illuminated_fraction{0.0}; /**< Of the disc, 0 to 1. */
    };

    /** @brief Where the sun stands at @p unix_time, seen from @p place. */
    ALPHA_API sky_position sun_position_at(double unix_time, const geographic_place& place) noexcept;

    /** @brief Where the moon stands at @p unix_time, seen from @p place, and its phase. */
    ALPHA_API moon_position moon_position_at(double unix_time, const geographic_place& place) noexcept;
} // namespace core
