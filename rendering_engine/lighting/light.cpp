// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/light.hpp>

#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/rect_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
#include <rendering_engine/lighting/tube_light.hpp>

namespace
{
    // A forward axis shorter than this carries no direction (a zero-scale
    // node); the light keeps the direction it already has.
    constexpr float degenerate_length = 1e-6f;
} // namespace

rendering_engine::light::light(light_type type) : m_type(type) {}

rendering_engine::light_type rendering_engine::light::type() const noexcept
{
    return m_type;
}

void rendering_engine::light::set_enabled(bool enabled) noexcept
{
    m_enabled = enabled;
}

bool rendering_engine::light::is_enabled() const noexcept
{
    return m_enabled;
}

void rendering_engine::copy_light_settings(const light& settings, light_proxy& out)
{
    out.type = settings.type();
    out.color = settings.color;
    out.intensity = settings.intensity;
    switch (settings.type())
    {
    case light_type::ambient:
        out.cast_shadow = false;
        break;
    case light_type::directional:
        out.cast_shadow = static_cast<const directional_light&>(settings).cast_shadow;
        break;
    case light_type::point:
    {
        const auto& point = static_cast<const point_light&>(settings);
        out.range = point.range;
        out.constant_attenuation = point.constant_attenuation;
        out.linear_attenuation = point.linear_attenuation;
        out.quadratic_attenuation = point.quadratic_attenuation;
        out.cast_shadow = point.cast_shadow;
        break;
    }
    case light_type::spot:
    {
        const auto& spot = static_cast<const spot_light&>(settings);
        out.range = spot.range;
        out.constant_attenuation = spot.constant_attenuation;
        out.linear_attenuation = spot.linear_attenuation;
        out.quadratic_attenuation = spot.quadratic_attenuation;
        out.inner_angle = spot.inner_angle;
        out.outer_angle = spot.outer_angle;
        out.cast_shadow = spot.cast_shadow;
        break;
    }
    case light_type::rect:
    {
        const auto& rect = static_cast<const rect_light&>(settings);
        out.range = rect.range;
        out.width = rect.width;
        out.height = rect.height;
        out.two_sided = rect.two_sided;
        out.cast_shadow = rect.cast_shadow;
        break;
    }
    case light_type::disc:
    {
        const auto& disc = static_cast<const disc_light&>(settings);
        out.range = disc.range;
        out.radius = disc.radius;
        out.two_sided = disc.two_sided;
        out.cast_shadow = disc.cast_shadow;
        break;
    }
    case light_type::tube:
    {
        const auto& tube = static_cast<const tube_light&>(settings);
        out.range = tube.range;
        out.radius = tube.radius;
        out.length = tube.length;
        out.cast_shadow = tube.cast_shadow;
        break;
    }
    }
}

void rendering_engine::place_light(const core::math::mat4& world, light_proxy& out)
{
    const bool positioned = out.type == light_type::point || out.type == light_type::spot || is_area_light(out.type);
    // A point light takes its node's axes too, which an IES profile it is
    // shaped by is oriented along.
    const bool directed = out.type == light_type::directional || out.type == light_type::point ||
                          out.type == light_type::spot || is_area_light(out.type);
    if (positioned)
    {
        // Column 3 of the world matrix is the world translation.
        out.position = core::math::vec3{world.m[12], world.m[13], world.m[14]};
    }
    if (directed)
    {
        // Column 0 is the world +X axis, the forward of the engine
        // convention; its length is the x scale.
        const core::math::vec3 forward{world.m[0], world.m[1], world.m[2]};
        const float forward_length = core::math::length(forward);
        if (forward_length > degenerate_length)
        {
            out.direction = forward / forward_length;
        }
    }
    if (directed)
    {
        // Column 1 is the world +Y axis, a rectangle's width, a disc's first
        // radius or a tube's axis, and an IES profile's horizontal angle 0,
        // made square to the forward axis so a sheared node still gives a
        // rectangle or a circle.
        const core::math::vec3 side{world.m[4], world.m[5], world.m[6]};
        const core::math::vec3 forward = core::math::normalize(out.direction);
        const core::math::vec3 across = side - forward * core::math::dot(side, forward);
        const float across_length = core::math::length(across);
        if (across_length > degenerate_length)
        {
            out.tangent = across / across_length;
        }
    }
}
