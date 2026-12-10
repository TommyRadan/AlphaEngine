// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/gradient.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rendering_engine::ui
{
    assets::color sample_gradient(const style_gradient& gradient, float t)
    {
        if (gradient.stops.empty())
        {
            return assets::color{0, 0, 0, 255};
        }
        t = std::clamp(t, 0.0f, 1.0f);
        if (t <= gradient.stops.front().position)
        {
            return gradient.stops.front().color;
        }
        for (std::size_t index = 1; index < gradient.stops.size(); ++index)
        {
            const gradient_stop& next = gradient.stops[index];
            if (t < next.position)
            {
                const gradient_stop& previous = gradient.stops[index - 1];
                const float span = next.position - previous.position;
                const float mix = span > 0.0f ? (t - previous.position) / span : 1.0f;
                const auto channel = [mix](std::uint8_t from, std::uint8_t to)
                {
                    return static_cast<std::uint8_t>(std::lround(
                        static_cast<float>(from) + (static_cast<float>(to) - static_cast<float>(from)) * mix));
                };
                return assets::color{channel(previous.color.r, next.color.r),
                                     channel(previous.color.g, next.color.g),
                                     channel(previous.color.b, next.color.b),
                                     channel(previous.color.a, next.color.a)};
            }
        }
        return gradient.stops.back().color;
    }

    float
    gradient_coordinate(const style_gradient& gradient, const core::math::vec2& local, const core::math::vec2& half)
    {
        if (gradient.kind == style_gradient::shape::linear)
        {
            const core::math::vec2 direction{std::sin(gradient.angle), -std::cos(gradient.angle)};
            const float length = std::fabs(2.0f * half.x * direction.x) + std::fabs(2.0f * half.y * direction.y);
            return (local.x * direction.x + local.y * direction.y) / std::max(length, 1e-4f) + 0.5f;
        }
        const core::math::vec2 center{(gradient.center_x - 0.5f) * 2.0f * half.x,
                                      (gradient.center_y - 0.5f) * 2.0f * half.y};
        const core::math::vec2 offset{local.x - center.x, local.y - center.y};
        const core::math::vec2 far{half.x + std::fabs(center.x), half.y + std::fabs(center.y)};
        if (gradient.circle)
        {
            const float radius = std::sqrt(far.x * far.x + far.y * far.y);
            return std::sqrt(offset.x * offset.x + offset.y * offset.y) / std::max(radius, 1e-4f);
        }
        constexpr float root_two = 1.41421356f;
        const float x = offset.x / std::max(far.x * root_two, 1e-4f);
        const float y = offset.y / std::max(far.y * root_two, 1e-4f);
        return std::sqrt(x * x + y * y);
    }

    std::vector<assets::color> bake_gradient_ramp(const style_gradient& gradient, std::size_t width)
    {
        std::vector<assets::color> ramp(width);
        for (std::size_t index = 0; index < width; ++index)
        {
            const float t = width > 1 ? static_cast<float>(index) / static_cast<float>(width - 1) : 0.0f;
            ramp[index] = sample_gradient(gradient, t);
        }
        return ramp;
    }

    core::math::vec4 gradient_vertex_parameters(const style_gradient& gradient, bool border)
    {
        const float mode = (gradient.kind == style_gradient::shape::linear ? 1.0f : 2.0f) + (border ? 2.0f : 0.0f);
        if (gradient.kind == style_gradient::shape::linear)
        {
            return core::math::vec4{mode, std::sin(gradient.angle), -std::cos(gradient.angle), 0.0f};
        }
        return core::math::vec4{mode, gradient.center_x, gradient.center_y, gradient.circle ? 1.0f : 0.0f};
    }
} // namespace rendering_engine::ui
