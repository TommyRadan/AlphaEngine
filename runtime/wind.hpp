// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wind.hpp
 * @brief The wind of the loaded scenes: gathers it from their components,
 *        lets the game set it, and answers how it blows at a point.
 *
 * The wind is the first active @ref wind_component's, or the one
 * @ref wind_system::set gave, which replaces it: what a weather system
 * drives. The active @ref wind_zone_component "wind zones" of every loaded
 * scene then change it around them. Without a component and without a set
 * wind the scenes have none, and what follows the wind goes by its own
 * settings.
 *
 * It blows by the simulation's clock (@c core::time::fixed_time): a wind at a
 * point is a function of its settings, the point and that clock, the same at
 * any frame rate, and stands still while the game is paused. The engine's
 * @c wind system reads the components before each fixed step's scripts, so
 * the step's forces are of its time, and the render extraction reads them
 * again and hands the wind to the renderer at the time the frame is drawn at,
 * between the last two steps.
 *
 * Owned by the engine (@c engine::wind, @c engine_services::wind).
 * Main-thread-only, as the scenes are.
 */

#pragma once

#include <optional>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace core
{
    struct time;
} // namespace core

namespace runtime
{
    struct scene_manager;

    /** @brief The wind of the loaded scenes (see the file comment). */
    class ALPHA_API wind_system
    {
    public:
        /** @brief Reads the wind and its zones from the active components of @p scenes, at @p time seconds of the
         *         simulation's clock. */
        void update(scene_manager& scenes, double time);

        /**
         * @brief Blows by @p settings from now on, in place of the scenes'
         *        component, until @ref clear. The gusts go on from where
         *        they are, so it may be called every frame to turn or
         *        freshen the wind smoothly.
         */
        void set(const rendering_engine::wind_settings& settings);

        /** @brief Gives the wind back to the scenes' component; none without one. */
        void clear();

        /** @brief Whether the wind is one @ref set gave. */
        bool is_set() const noexcept
        {
            return m_set.has_value();
        }

        /** @brief Whether there is a wind. */
        bool active() const noexcept
        {
            return m_field.active();
        }

        /** @brief The settings it blows by, held to their ranges; the last ones without a wind. */
        const rendering_engine::wind_settings& settings() const noexcept
        {
            return m_field.settings();
        }

        /** @brief The time it is read at, in seconds of the simulation's clock. */
        double time() const noexcept
        {
            return m_time;
        }

        /** @brief The wind's velocity at the world point @p position now, in metres per second; 0 without a wind. */
        core::math::vec3 at(const core::math::dvec3& position) const;

        /** @brief @ref at at @p time seconds of the simulation's clock, by the settings and zones of now. */
        core::math::vec3 at(const core::math::dvec3& position, double time) const;

        /** @brief How strongly it blows at @p position now, from 0 to 1 (@ref rendering_engine::wind_level). */
        float level(const core::math::dvec3& position) const;

        /** @brief The wind itself, as the renderer takes it. */
        const rendering_engine::wind_field& field() const noexcept
        {
            return m_field;
        }

    private:
        void apply();

        rendering_engine::wind_field m_field;
        std::optional<rendering_engine::wind_settings> m_set;
        // The component's, as of the last update.
        std::optional<rendering_engine::wind_settings> m_component;
        double m_time{0.0};
    };

    /**
     * @brief Hands @p wind, read again from @p scenes, to the render worlds
     *        they draw into, at the time the poses of the frame are blended
     *        at. Run by the engine's render extraction, paused or not, so an
     *        edited wind shows.
     */
    ALPHA_API void extract_wind(scene_manager& scenes, wind_system& wind, const core::time& clock);
} // namespace runtime
