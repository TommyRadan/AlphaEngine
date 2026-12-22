// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/ephemeris.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>

#include <core/math/dvec3.hpp>

namespace core
{
    namespace
    {
        constexpr double degree = std::numbers::pi / 180.0;
        constexpr double earth_radius_km = 6378.14;
        // The Earth's polar radius over its equatorial one.
        constexpr double earth_flattening = 0.99664719;
        constexpr double astronomical_unit_km = 149597870.7;

        double sin_degrees(double angle) noexcept
        {
            return std::sin(angle * degree);
        }

        double cos_degrees(double angle) noexcept
        {
            return std::cos(angle * degree);
        }

        // An angle in degrees brought into 0 to below 360.
        double wrap_turn(double angle) noexcept
        {
            const double wrapped = std::fmod(angle, 360.0);
            const double turned = wrapped < 0.0 ? wrapped + 360.0 : wrapped;
            // A tiny negative angle rounds up to the full turn.
            return turned < 360.0 ? turned : 0.0;
        }

        // What the series of both bodies are functions of.
        struct instant
        {
            double days;      // Since J2000.0, 2000-01-01T12:00.
            double centuries; // Julian ones, since the same.
            double node;      // The longitude of the moon's ascending node, which drives the nutation.
            double nutation;  // In longitude, degrees.
            double obliquity; // Of the ecliptic, degrees, with its nutation.
        };

        instant instant_of(double unix_time) noexcept
        {
            instant at{};
            at.days = unix_time / seconds_per_day - 10957.5;
            at.centuries = at.days / 36525.0;
            at.node = 125.04 - 1934.136 * at.centuries;
            at.nutation = -0.00478 * sin_degrees(at.node);
            at.obliquity = 23.439291 - 0.0130042 * at.centuries + 0.00256 * cos_degrees(at.node);
            return at;
        }

        // A body as seen from the Earth's centre, on the ecliptic of date.
        struct ecliptic_position
        {
            double longitude; // Degrees.
            double latitude;  // Degrees.
            double distance;  // Kilometres.
        };

        // Meeus, chapter 25, as the NOAA Solar Calculator uses it.
        ecliptic_position sun_ecliptic(const instant& at) noexcept
        {
            const double t = at.centuries;
            const double mean_longitude = 280.46646 + t * (36000.76983 + t * 0.0003032);
            const double anomaly = 357.52911 + t * (35999.05029 - t * 0.0001537);
            const double eccentricity = 0.016708634 - t * (0.000042037 + t * 0.0000001267);
            const double center = (1.914602 - t * (0.004817 + t * 0.000014)) * sin_degrees(anomaly) +
                                  (0.019993 - t * 0.000101) * sin_degrees(2.0 * anomaly) +
                                  0.000289 * sin_degrees(3.0 * anomaly);
            constexpr double aberration = 0.00569;
            const double radius = 1.000001018 * (1.0 - eccentricity * eccentricity) /
                                  (1.0 + eccentricity * cos_degrees(anomaly + center));
            return {mean_longitude + center - aberration + at.nutation, 0.0, radius * astronomical_unit_km};
        }

        // One periodic term of the moon's longitude (a sine, millionths of a degree) and distance (a
        // cosine, metres), over multiples of the elongation, the sun's and the moon's anomalies and the
        // argument of latitude.
        struct longitude_term
        {
            int elongation;
            int sun_anomaly;
            int moon_anomaly;
            int latitude_argument;
            double longitude;
            double distance;
        };

        constexpr std::array<longitude_term, 21> longitude_terms = {{
            {0, 0, 1, 0, 6288774.0, -20905355.0}, {2, 0, -1, 0, 1274027.0, -3699111.0},
            {2, 0, 0, 0, 658314.0, -2955968.0},   {0, 0, 2, 0, 213618.0, -569925.0},
            {0, 1, 0, 0, -185116.0, 48888.0},     {0, 0, 0, 2, -114332.0, -3149.0},
            {2, 0, -2, 0, 58793.0, 246158.0},     {2, -1, -1, 0, 57066.0, -152138.0},
            {2, 0, 1, 0, 53322.0, -170733.0},     {2, -1, 0, 0, 45758.0, -204586.0},
            {0, 1, -1, 0, -40923.0, -129620.0},   {1, 0, 0, 0, -34720.0, 108743.0},
            {0, 1, 1, 0, -30383.0, 104755.0},     {2, 0, 0, -2, 15327.0, 10321.0},
            {0, 0, 1, 2, -12528.0, 0.0},          {0, 0, 1, -2, 10980.0, 79661.0},
            {4, 0, -1, 0, 10675.0, -34782.0},     {0, 0, 3, 0, 10034.0, -23210.0},
            {4, 0, -2, 0, 8548.0, -21636.0},      {2, 1, -1, 0, -7888.0, 24208.0},
            {2, 1, 0, 0, -6766.0, 30824.0},
        }};

        // One periodic term of the moon's latitude, likewise.
        struct latitude_term
        {
            int elongation;
            int sun_anomaly;
            int moon_anomaly;
            int latitude_argument;
            double latitude;
        };

        constexpr std::array<latitude_term, 11> latitude_terms = {{
            {0, 0, 0, 1, 5128122.0},
            {0, 0, 1, 1, 280602.0},
            {0, 0, 1, -1, 277693.0},
            {2, 0, 0, -1, 173237.0},
            {2, 0, -1, 1, 55413.0},
            {2, 0, -1, -1, 46271.0},
            {2, 0, 0, 1, 32573.0},
            {0, 0, 2, 1, 17198.0},
            {2, 0, 1, -1, 9266.0},
            {0, 0, 2, -1, 8822.0},
            {2, -1, 0, -1, 8216.0},
        }};

        ecliptic_position moon_ecliptic(const instant& at) noexcept
        {
            const double t = at.centuries;
            const double mean_longitude = 218.3164477 + t * (481267.88123421 - t * 0.0015786);
            const double elongation = 297.8501921 + t * (445267.1114034 - t * 0.0018819);
            const double sun_anomaly = 357.5291092 + t * (35999.0502909 - t * 0.0001536);
            const double moon_anomaly = 134.9633964 + t * (477198.8675055 + t * 0.0087414);
            const double latitude_argument = 93.2720950 + t * (483202.0175233 - t * 0.0036539);
            const auto argument_of = [&](const auto& term)
            {
                return term.elongation * elongation + term.sun_anomaly * sun_anomaly +
                       term.moon_anomaly * moon_anomaly + term.latitude_argument * latitude_argument;
            };

            ecliptic_position moon{mean_longitude + at.nutation, 0.0, 385000.56};
            for (const longitude_term& term : longitude_terms)
            {
                const double argument = argument_of(term);
                moon.longitude += term.longitude * 1e-6 * sin_degrees(argument);
                moon.distance += term.distance * 1e-3 * cos_degrees(argument);
            }
            for (const latitude_term& term : latitude_terms)
            {
                moon.latitude += term.latitude * 1e-6 * sin_degrees(argument_of(term));
            }
            return moon;
        }

        // From the Earth's centre, in kilometres: +X to the equinox of date, +Z to the celestial pole.
        math::dvec3 equatorial_of(const ecliptic_position& body, const instant& at) noexcept
        {
            const double across = body.distance * cos_degrees(body.latitude);
            const double x = across * cos_degrees(body.longitude);
            const double y = across * sin_degrees(body.longitude);
            const double z = body.distance * sin_degrees(body.latitude);
            const double cos_tilt = cos_degrees(at.obliquity);
            const double sin_tilt = sin_degrees(at.obliquity);
            return {x, y * cos_tilt - z * sin_tilt, y * sin_tilt + z * cos_tilt};
        }

        // The angle the Earth has turned the place's meridian from the equinox of date, in degrees.
        double sidereal_angle(const instant& at, double longitude) noexcept
        {
            // The whole turns are dropped first, so the fast term keeps its digits.
            const double turned = 360.0 * std::fmod(at.days, 1.0) + 0.98564736629 * at.days;
            const double equinoxes = at.nutation * cos_degrees(at.obliquity);
            return wrap_turn(280.46061837 + turned + 0.000387933 * at.centuries * at.centuries + equinoxes + longitude);
        }

        sky_position seen_from(const math::dvec3& body, const instant& at, const geographic_place& place) noexcept
        {
            const double sidereal = sidereal_angle(at, place.longitude);
            const double cos_sidereal = cos_degrees(sidereal);
            const double sin_sidereal = sin_degrees(sidereal);
            const double cos_latitude = cos_degrees(place.latitude);
            const double sin_latitude = sin_degrees(place.latitude);

            // The place on the flattened Earth.
            const double reduced = std::atan2(earth_flattening * sin_latitude, cos_latitude);
            const double from_axis = earth_radius_km * std::cos(reduced);
            const double x = body.x - from_axis * cos_sidereal;
            const double y = body.y - from_axis * sin_sidereal;
            const double z = body.z - earth_radius_km * earth_flattening * std::sin(reduced);

            // Turned to the meridian, then tilted to the horizon.
            const double outward = x * cos_sidereal + y * sin_sidereal;
            const double east = y * cos_sidereal - x * sin_sidereal;
            const double north = z * cos_latitude - outward * sin_latitude;
            const double up = z * sin_latitude + outward * cos_latitude;

            const double level = std::hypot(east, north);
            const double distance = std::hypot(level, up);
            sky_position position;
            position.direction = math::dvec3{east / distance, north / distance, up / distance};
            position.altitude = std::atan2(up, level) / degree;
            position.azimuth = wrap_turn(std::atan2(east, north) / degree);
            return position;
        }

        std::chrono::year_month_day chrono_date(const calendar_date& date) noexcept
        {
            return std::chrono::year{date.year} / std::chrono::month{static_cast<unsigned>(date.month)} /
                   std::chrono::day{static_cast<unsigned>(date.day)};
        }
    } // namespace

    bool is_valid(const calendar_date& date) noexcept
    {
        // Ranged first: chrono's fields narrow what they are given.
        return date.year >= 1 && date.year <= 9999 && date.month >= 1 && date.month <= 12 && date.day >= 1 &&
               date.day <= 31 && chrono_date(date).ok();
    }

    double unix_time_of(const calendar_date& date) noexcept
    {
        const std::chrono::sys_days days{chrono_date(date)};
        return static_cast<double>(days.time_since_epoch().count()) * seconds_per_day;
    }

    calendar_date date_of(double unix_time) noexcept
    {
        // A time that is not a number reads as the first day.
        const double held = unix_time >= first_unix_time ? std::min(unix_time, last_unix_time) : first_unix_time;
        const std::chrono::sys_days days{
            std::chrono::days{static_cast<std::int32_t>(std::floor(held / seconds_per_day))}};
        const std::chrono::year_month_day date{days};
        return {static_cast<int>(date.year()),
                static_cast<std::int32_t>(static_cast<unsigned>(date.month())),
                static_cast<std::int32_t>(static_cast<unsigned>(date.day()))};
    }

    double seconds_of_day(double unix_time) noexcept
    {
        const double seconds = unix_time - std::floor(unix_time / seconds_per_day) * seconds_per_day;
        return seconds >= 0.0 && seconds < seconds_per_day ? seconds : 0.0;
    }

    std::optional<calendar_date> parse_date(std::string_view text) noexcept
    {
        if (text.size() != 10 || text[4] != '-' || text[7] != '-')
        {
            return std::nullopt;
        }
        const auto read = [text](std::size_t offset, std::size_t digits, std::int32_t& value)
        {
            const char* first = text.data() + offset;
            const char* last = first + digits;
            // from_chars takes a sign, which a date has not.
            return *first != '-' && std::from_chars(first, last, value).ptr == last;
        };
        calendar_date date;
        if (!read(0, 4, date.year) || !read(5, 2, date.month) || !read(8, 2, date.day) || !is_valid(date))
        {
            return std::nullopt;
        }
        return date;
    }

    std::string to_string(const calendar_date& date)
    {
        std::array<char, 40> text{};
        const int length = std::snprintf(text.data(), text.size(), "%04d-%02d-%02d", date.year, date.month, date.day);
        return std::string(text.data(), static_cast<std::size_t>(std::max(length, 0)));
    }

    sky_position sun_position_at(double unix_time, const geographic_place& place) noexcept
    {
        const instant at = instant_of(unix_time);
        return seen_from(equatorial_of(sun_ecliptic(at), at), at, place);
    }

    moon_position moon_position_at(double unix_time, const geographic_place& place) noexcept
    {
        const instant at = instant_of(unix_time);
        const ecliptic_position sun = sun_ecliptic(at);
        const ecliptic_position moon = moon_ecliptic(at);

        moon_position result;
        result.sky = seen_from(equatorial_of(moon, at), at, place);
        result.distance = moon.distance;
        result.phase = wrap_turn(moon.longitude - sun.longitude) / 360.0;

        // The angle between the two as the Earth sees them, then the one between the Earth and the sun as
        // the moon does (Meeus, chapter 48).
        const double cos_apart = cos_degrees(moon.latitude) * cos_degrees(moon.longitude - sun.longitude);
        const double sin_apart = std::sqrt(std::max(0.0, 1.0 - cos_apart * cos_apart));
        const double phase_angle = std::atan2(sun.distance * sin_apart, moon.distance - sun.distance * cos_apart);
        result.illuminated_fraction = 0.5 * (1.0 + std::cos(phase_angle));
        return result;
    }
} // namespace core
