// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wind_component.hpp
 * @brief Component that gives its scene a wind.
 */

#pragma once

#include <rendering_engine/wind/wind_field.hpp>

namespace runtime
{
    /**
     * @brief Gives the loaded scenes a wind: a direction, a speed and its
     *        gusts (rendering_engine/wind/wind_field.hpp), which the
     *        foliage, the particles, the clouds, the soft bodies and the
     *        sounds follow.
     *
     * The wind is one for every loaded scene and the same everywhere but in
     * its zones (@ref wind_zone_component), so where the node stands does
     * not matter. While several are active the first one counts, scene by
     * scene and in the order of the hierarchy; an inactive node's does not,
     * and a wind set on the engine's @ref wind_system replaces it. Its
     * settings may be changed at any time and apply from the next fixed
     * step, the gusts going on from where they are.
     */
    struct wind_component
    {
        /** @brief The wind's direction, speed, gusts and profile over height. */
        rendering_engine::wind_settings settings{};
    };
} // namespace runtime
