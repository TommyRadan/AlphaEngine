// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file time_of_day_component.hpp
 * @brief Component that keeps a date and a time over a place on the Earth
 *        and turns the scene's sun and moon to where they then stand.
 */

#pragma once

#include <string>

#include <core/ephemeris.hpp>
#include <core/export.hpp>

namespace runtime
{
    struct node;
    struct scene_manager;

    /**
     * @brief The date and time of a scene, and the lights of its sky.
     *
     * Every frame the engine's @c time_of_day system
     * (@ref tick_times_of_day) advances the time by the frame's game time
     * times @ref time_scale, then turns the lights the component names to
     * shine from where the sun and the moon stand (core/ephemeris.hpp) and
     * sets their intensity. A paused game holds the time but still places the
     * lights, so a change made in the editor shows at once. A disabled node's
     * component does neither.
     *
     * The time is UTC: a place's local time is the game's to work out. World
     * +X is east, +Y north and +Z up at the place.
     *
     * The lights are directional @c light components on nodes of the same
     * scene, found by name each frame, so they may come and go. The component
     * owns their nodes' rotation and their intensity and leaves their colour
     * and everything else alone.
     *
     * The atmosphere takes a scene's first enabled directional light as its
     * sun (@c renderer::set_atmosphere), so the sun's node belongs before the
     * moon's. With an atmosphere the air's dimming is the renderer's: the sun
     * keeps @ref sun_intensity, its light outside the air, until twilight
     * ends, for the sky to glow by. Without one the component dims both
     * lights toward the horizon and puts them out as they set.
     */
    struct ALPHA_API time_of_day_component
    {
        /** @brief How many seconds pass per second of game time: 0 holds the time, 1 is real time, 1440 a day a minute.
         */
        double time_scale() const noexcept
        {
            return m_time_scale;
        }

        /** @brief Sets @ref time_scale; false, changing nothing, for a negative or non-finite one. */
        bool set_time_scale(double scale) noexcept;

        /** @brief The time, in seconds since 1970-01-01T00:00:00 UTC. */
        double unix_time() const noexcept
        {
            return m_unix_time;
        }

        /**
         * @brief Sets @ref unix_time; false, changing nothing, for one outside years 1 to 9999, where the
         *        calendar ends.
         */
        bool set_unix_time(double unix_time) noexcept;

        /** @brief The date, in UTC. */
        core::calendar_date date() const noexcept
        {
            return core::date_of(m_unix_time);
        }

        /** @brief Sets the date and keeps the time of day; false, changing nothing, for an invalid date. */
        bool set_date(const core::calendar_date& date) noexcept;

        /** @brief The hours since midnight UTC, from 0 to below 24. */
        double hours() const noexcept
        {
            return core::seconds_of_day(m_unix_time) / 3600.0;
        }

        /**
         * @brief Sets the hours since midnight UTC and keeps the date; false, changing nothing, outside 0 to 24.
         *        24 is the next day's midnight.
         */
        bool set_hours(double hours) noexcept;

        /** @brief The place the sky is seen from. */
        const core::geographic_place& place() const noexcept
        {
            return m_place;
        }

        /**
         * @brief Sets @ref place; false, changing nothing, for a latitude outside -90 to 90 or a longitude
         *        outside -180 to 180.
         */
        bool set_place(const core::geographic_place& place) noexcept;

        /** @brief Where the sun stands now. */
        core::sky_position sun_position() const noexcept
        {
            return core::sun_position_at(m_unix_time, m_place);
        }

        /** @brief Where the moon stands now, its phase and how much of it is lit. */
        core::moon_position moon_position() const noexcept
        {
            return core::moon_position_at(m_unix_time, m_place);
        }

        /**
         * @brief Advances the time by @p game_seconds times @ref time_scale, holding at the calendar's end, and
         *        places the lights in @p owner's scene.
         */
        void tick(node& owner, double game_seconds);

        /** @brief The name of the node whose light is the sun; empty for none. */
        std::string sun;
        /** @brief The name of the node whose light is the moon; empty for none. */
        std::string moon;
        /** @brief The sun's intensity high in the sky; with an atmosphere, outside the air. */
        float sun_intensity{1.0f};
        /** @brief The full moon's intensity, likewise. A phase gives the share of it that the moon's disc is lit. */
        float moon_intensity{0.02f};

    private:
        // Noon at the March equinox of 2024.
        double m_unix_time{1710936000.0};
        double m_time_scale{1.0};
        core::geographic_place m_place;
    };

    /**
     * @brief Ticks every active time of day of every enabled scene of
     *        @p scenes by @p game_seconds: the engine's @c time_of_day system.
     */
    ALPHA_API void tick_times_of_day(scene_manager& scenes, double game_seconds);

    /**
     * @brief The active time of day of @p scenes' enabled scenes, or
     *        @c nullptr when they have none. A game has one; which is returned
     *        of several in the same scene is unspecified.
     */
    ALPHA_API time_of_day_component* find_time_of_day(scene_manager& scenes);
} // namespace runtime
