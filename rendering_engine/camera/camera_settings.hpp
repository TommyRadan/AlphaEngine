// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file camera_settings.hpp
 * @brief Default camera configuration, from `settings.json`'s `camera` section.
 */

#pragma once

#include <core/math/constants.hpp>

namespace rendering_engine
{
    /** @brief Camera configuration. */
    struct camera_settings
    {
        /** @brief Vertical field of view of the perspective camera, in degrees. */
        float field_of_view{70.0f};
    };

    /**
     * @brief The vertical field of view of @p settings in radians, the unit
     *        @ref perspective_camera takes.
     */
    constexpr float field_of_view_radians(const camera_settings& settings) noexcept
    {
        return settings.field_of_view * (core::math::pi / 180.0f);
    }
} // namespace rendering_engine
