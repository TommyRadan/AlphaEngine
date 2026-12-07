// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/area_light_sampling.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace rendering_engine
{
    namespace math = core::math;

    namespace
    {
        // Two unit vectors at right angles to the unit vector @p axis and to
        // each other, from the world axis least aligned with it.
        void axis_frame(const math::vec3& axis, math::vec3& b1, math::vec3& b2) noexcept
        {
            const math::vec3 helper =
                std::abs(axis.z) < 0.9f ? math::vec3{0.0f, 0.0f, 1.0f} : math::vec3{1.0f, 0.0f, 0.0f};
            b1 = math::normalize(math::cross(axis, helper));
            b2 = math::cross(axis, b1);
        }
    } // namespace

    float area_light_surface_area(const area_light_surface& surface) noexcept
    {
        switch (surface.shape)
        {
        case area_light_shape::rect:
            return 4.0f * math::length(math::cross(surface.axis_x, surface.axis_y));
        case area_light_shape::disc:
            return math::pi * math::length(math::cross(surface.axis_x, surface.axis_y));
        case area_light_shape::tube:
            return 2.0f * math::pi * surface.radius * 2.0f * math::length(surface.axis_x) +
                   4.0f * math::pi * surface.radius * surface.radius;
        }
        return 0.0f;
    }

    area_light_point sample_area_light(const area_light_surface& surface, float u, float v, float w) noexcept
    {
        area_light_point out;
        if (surface.shape == area_light_shape::rect || surface.shape == area_light_shape::disc)
        {
            out.normal = math::normalize(math::cross(surface.axis_x, surface.axis_y));
            float a = 2.0f * u - 1.0f;
            float b = 2.0f * v - 1.0f;
            if (surface.shape == area_light_shape::disc)
            {
                // Uniform by area: the radius goes as the square root.
                const float r = std::sqrt(u);
                const float phi = 2.0f * math::pi * v;
                a = r * std::cos(phi);
                b = r * std::sin(phi);
            }
            out.position = surface.center + surface.axis_x * a + surface.axis_y * b;
            return out;
        }

        const float half_length = math::length(surface.axis_x);
        const math::vec3 axis = half_length > 0.0f ? surface.axis_x / half_length : math::vec3{1.0f, 0.0f, 0.0f};
        math::vec3 b1;
        math::vec3 b2;
        axis_frame(axis, b1, b2);
        const float cylinder = 2.0f * math::pi * surface.radius * 2.0f * half_length;
        const float caps = 4.0f * math::pi * surface.radius * surface.radius;
        const float phi = 2.0f * math::pi * v;
        const math::vec3 around = b1 * std::cos(phi) + b2 * std::sin(phi);
        if (w * (cylinder + caps) < cylinder)
        {
            out.normal = around;
            out.position = surface.center + axis * ((2.0f * u - 1.0f) * half_length) + around * surface.radius;
            return out;
        }
        // A cap: the rest of w picks the end, u the height over a hemisphere
        // uniformly by area (Archimedes: uniform in cos theta).
        const float rest = std::clamp((w * (cylinder + caps) - cylinder) / caps, 0.0f, 1.0f);
        const float end = rest < 0.5f ? 1.0f : -1.0f;
        const float cos_theta = u;
        const float sin_theta = std::sqrt(std::max(1.0f - cos_theta * cos_theta, 0.0f));
        out.normal = axis * (end * cos_theta) + around * sin_theta;
        out.position = surface.center + axis * (end * half_length) + out.normal * surface.radius;
        return out;
    }
} // namespace rendering_engine
