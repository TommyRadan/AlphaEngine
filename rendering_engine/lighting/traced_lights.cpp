// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/traced_lights.hpp>

#include <cmath>

#include <core/math/math.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        std::array<float, 4> four(const math::vec3& v, float w = 0.0f)
        {
            return {v.x, v.y, v.z, w};
        }
    } // namespace

    uint32_t traced_light_type(light_type type) noexcept
    {
        switch (type)
        {
        case light_type::directional:
            return 1;
        case light_type::point:
            return 2;
        case light_type::spot:
            return 3;
        case light_type::rect:
            return 4;
        case light_type::disc:
            return 5;
        case light_type::tube:
            return 6;
        case light_type::ambient:
            // The ambient term is not a traced light.
            break;
        }
        return 0;
    }

    std::optional<traced_light> pack_traced_light(const light_proxy& light) noexcept
    {
        const uint32_t code = traced_light_type(light.type);
        if (code == 0)
        {
            return std::nullopt;
        }
        // A directional, spot or area light needs a direction; one without
        // would light everything with NaN.
        const float reach = math::length(light.direction);
        if (code != 2 && !(reach > 1e-8f))
        {
            return std::nullopt;
        }
        traced_light out;
        out.color = four(light.color * light.intensity);
        out.type = code;
        out.position_range = four(light.position, light.range);
        if (code >= 4)
        {
            // The surface's axes, as the lit materials' packing has them
            // (packed_lights.cpp): a rect's half extents or a disc's radius
            // axes, emitting along their cross product, which is the light's
            // direction; a tube's half axis and its radius.
            const math::vec3 forward = light.direction / reach;
            const math::vec3 across = math::normalize(light.tangent);
            const math::vec3 up = math::cross(forward, across);
            const float two_sided = light.two_sided ? 1.0f : 0.0f;
            if (light.type == light_type::rect)
            {
                out.direction_outer = four(across * (0.5f * light.width), two_sided);
                out.attenuation_inner = four(up * (0.5f * light.height));
            }
            else if (light.type == light_type::disc)
            {
                out.direction_outer = four(across * light.radius, two_sided);
                out.attenuation_inner = four(up * light.radius);
            }
            else
            {
                out.direction_outer = four(across * (0.5f * light.length));
                out.attenuation_inner = {light.radius, 0.0f, 0.0f, 0.0f};
            }
            return out;
        }
        out.direction_outer = four(math::normalize(light.direction), std::cos(light.outer_angle));
        out.attenuation_inner = {light.constant_attenuation,
                                 light.linear_attenuation,
                                 light.quadratic_attenuation,
                                 std::cos(light.inner_angle)};
        return out;
    }

    void pack_traced_lights(std::span<const light_proxy> lights, std::vector<traced_light>& out)
    {
        for (const light_proxy& light : lights)
        {
            if (const std::optional<traced_light> traced = pack_traced_light(light); traced.has_value())
            {
                out.push_back(*traced);
            }
        }
    }

    void pack_traced_lights(std::span<const light_proxy* const> lights, std::vector<traced_light>& out)
    {
        for (const light_proxy* light : lights)
        {
            if (light == nullptr)
            {
                continue;
            }
            if (const std::optional<traced_light> traced = pack_traced_light(*light); traced.has_value())
            {
                out.push_back(*traced);
            }
        }
    }

    core::math::vec3 traced_ambient(std::span<const light_proxy* const> lights) noexcept
    {
        math::vec3 sum{0.0f, 0.0f, 0.0f};
        for (const light_proxy* light : lights)
        {
            if (light != nullptr && light->type == light_type::ambient)
            {
                sum = sum + light->color * light->intensity;
            }
        }
        return sum;
    }
} // namespace rendering_engine
