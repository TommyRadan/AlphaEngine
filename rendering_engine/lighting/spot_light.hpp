// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/light.hpp>

namespace rendering_engine
{
    // Cone-shaped light radiating from a point along a direction, falling
    // off with distance like a point_light and with angle within a cone.
    // The point and the direction are its owner's world position and
    // forward (+X) axis (see @ref place_light).
    struct ALPHA_API spot_light : light
    {
        spot_light();

        /**
         * @brief A new spot light on the constructor's terms, made in the engine's
         *        code. Game code makes one this way: one a game module library
         *        made itself may carry the library's copy of its virtual table
         *        (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<spot_light> create();

        // Distance at which the light fades to nothing, through the same
        // window as point_light::range. 0 means no range.
        float range{0.0f};

        // Constant / linear / quadratic attenuation coefficients, matching
        // point_light: 1 / (constant + linear*d + quadratic*d*d), times
        // the range window.
        float constant_attenuation{1.0f};
        float linear_attenuation{0.0f};
        float quadratic_attenuation{1.0f};

        // Half-angle, in radians, of the outer cone past which the light
        // contributes nothing.
        float outer_angle{0.523598776f}; // 30 degrees

        // Half-angle, in radians, of the inner cone within which the light
        // is at full intensity; the shader smoothsteps the falloff between
        // this and outer_angle. Values at or past outer_angle collapse the
        // penumbra to a hard edge.
        float inner_angle{0.349065850f}; // 20 degrees

        // When true this light renders its depth from its point of view into
        // a tile of the shadow atlas and the lit materials sample it to
        // occlude its contribution. The view's most relevant shadow-casting
        // spot lights cast, as many as the shadow settings allow and the
        // atlas holds (see rendering_engine::view_lights); the rest light
        // without casting.
        bool cast_shadow{false};
    };
} // namespace rendering_engine
