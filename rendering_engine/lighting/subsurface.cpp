// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/subsurface.hpp>

#include <algorithm>
#include <cmath>

namespace
{
    float held_spread(float spread)
    {
        return std::clamp(spread, rendering_engine::subsurface_min_spread, rendering_engine::subsurface_max_spread);
    }

    float normal_pdf(float x)
    {
        return std::exp(-0.5f * x * x) * 0.3989422804f;
    }

    // Page's tanh fit of the standard normal distribution, as the shader
    // computes it.
    float normal_cdf(float x)
    {
        return 0.5f + 0.5f * std::tanh(0.7978845608f * (x + 0.044715f * x * x * x));
    }
} // namespace

namespace rendering_engine
{
    core::math::vec3 subsurface_spread(const core::math::vec3& color, float radius, float curvature) noexcept
    {
        const float scale = radius * curvature;
        return core::math::vec3{
            held_spread(color.x * scale), held_spread(color.y * scale), held_spread(color.z * scale)};
    }

    float subsurface_diffuse(float n_dot_l, float spread) noexcept
    {
        const float sine = std::clamp(n_dot_l, -1.0f, 1.0f);
        const float cosine = std::sqrt(1.0f - sine * sine);
        const float u = std::asin(sine) / spread;
        const float term = sine * normal_cdf(u) + spread * normal_pdf(u) * cosine;
        return std::max(std::exp(-0.5f * spread * spread) * term, 0.0f);
    }

    float subsurface_diffuse_reference(float n_dot_l, float spread) noexcept
    {
        // The Gaussian of the arc's angle, over four standard deviations
        // either side, weighting the clamped cosine of the light's angle
        // above the terminator at each point of the arc.
        const double angle = std::asin(static_cast<double>(std::clamp(n_dot_l, -1.0f, 1.0f)));
        const double sigma = spread;
        constexpr int steps = 2000;
        double sum = 0.0;
        double weight = 0.0;
        for (int i = -steps; i <= steps; ++i)
        {
            const double x = 4.0 * sigma * static_cast<double>(i) / static_cast<double>(steps);
            const double g = std::exp(-0.5 * x * x / (sigma * sigma));
            sum += g * std::max(std::sin(angle - x), 0.0);
            weight += g;
        }
        return static_cast<float>(sum / weight);
    }

    core::math::vec3 subsurface_shadow(float shadow, const core::math::vec3& color) noexcept
    {
        const float s = std::clamp(shadow, 0.0f, 1.0f);
        return core::math::vec3{std::pow(s, 1.0f / (1.0f + color.x)),
                                std::pow(s, 1.0f / (1.0f + color.y)),
                                std::pow(s, 1.0f / (1.0f + color.z))};
    }

    float subsurface_terminator_shadow(float shadow, float n_dot_l, const core::math::vec3& spread) noexcept
    {
        const float band = std::sin(std::max(spread.x, std::max(spread.y, spread.z)));
        return std::max(shadow, std::clamp(1.0f - n_dot_l / band, 0.0f, 1.0f));
    }
} // namespace rendering_engine
