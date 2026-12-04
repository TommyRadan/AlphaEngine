// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/light.hpp>

namespace rendering_engine
{
    // Omni-directional light radiating from a point and falling off with
    // distance. The point is its owner's world position (see
    // @ref place_light).
    struct ALPHA_API point_light : light
    {
        point_light();

        /**
         * @brief A new point light on the constructor's terms, made in the engine's
         *        code. Game code makes one this way: one a game module library
         *        made itself may carry the library's copy of its virtual table
         *        (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<point_light> create();

        // Distance at which the light fades to nothing: its falloff is
        // multiplied by a window, (1 - (d / range)^4)^2, that eases it to
        // zero there (shaders/include/lights.hlsli). 0 means no range: the
        // falloff alone, never windowed.
        float range{0.0f};

        // Constant / linear / quadratic attenuation coefficients:
        // 1 / (constant + linear*d + quadratic*d*d), times the range
        // window. The defaults are the inverse-square law, kept finite at
        // the light by the constant.
        float constant_attenuation{1.0f};
        float linear_attenuation{0.0f};
        float quadratic_attenuation{1.0f};

        // When true this light renders its depth from its position into six
        // tiles of the shadow atlas, one per cube face, and the lit materials
        // sample them to occlude its contribution. The view's most relevant
        // shadow-casting point lights cast, as many as the shadow settings
        // allow and the atlas holds (see rendering_engine::view_lights); the
        // rest light without casting.
        bool cast_shadow{false};
    };
} // namespace rendering_engine
