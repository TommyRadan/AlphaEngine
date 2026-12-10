// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/shadow.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine::ui
{
    namespace
    {
        // The shader's error function: Abramowitz and Stegun's 7.1.27, within 5e-4 of the true one.
        float erf_approx(float x)
        {
            const float sign = x < 0.0f ? -1.0f : 1.0f;
            const float a = std::abs(x);
            float t = 1.0f + (0.278393f + (0.230389f + 0.078108f * (a * a)) * a) * a;
            t *= t;
            return sign - sign / (t * t);
        }

        // The blurred box's coverage along x at height y, exactly integrated over the row of the rounded rect there.
        float shadow_row(float x, float y, float sigma, float radius, core::math::vec2 half_size)
        {
            const float delta = std::min(half_size.y - radius - std::abs(y), 0.0f);
            const float curved = half_size.x - radius + std::sqrt(std::max(0.0f, radius * radius - delta * delta));
            const float scale = std::sqrt(0.5f) / sigma;
            return 0.5f * (erf_approx((x + curved) * scale) - erf_approx((x - curved) * scale));
        }

        float gaussian(float x, float sigma)
        {
            constexpr float pi = 3.14159265358979f;
            return std::exp(-(x * x) / (2.0f * sigma * sigma)) / (std::sqrt(2.0f * pi) * sigma);
        }
    } // namespace

    float shadow_sigma(float blur)
    {
        return std::max(blur * 0.5f, min_shadow_sigma);
    }

    shadow_rect shadow_box(const style_shadow& shadow, core::math::vec2 half_size, float radius)
    {
        const float grow = shadow.inset ? -shadow.spread : shadow.spread;
        shadow_rect out;
        out.center = core::math::vec2{shadow.offset_x, shadow.offset_y};
        out.half_size = core::math::vec2{std::max(half_size.x + grow, 0.0f), std::max(half_size.y + grow, 0.0f)};
        out.radius = radius > 0.0f ? std::max(radius + grow, 0.0f) : 0.0f;
        return out;
    }

    float shadow_reach(const style_shadow& shadow)
    {
        return std::max(std::abs(shadow.offset_x), std::abs(shadow.offset_y)) + std::max(shadow.spread, 0.0f) +
               3.0f * shadow_sigma(shadow.blur);
    }

    float rounded_box_shadow(core::math::vec2 point, core::math::vec2 half_size, float radius, float sigma)
    {
        radius = std::min(radius, std::min(half_size.x, half_size.y));
        // The Gaussian along y, over the rows of the box within three deviations of the point.
        const float low = point.y - half_size.y;
        const float high = point.y + half_size.y;
        const float start = std::clamp(-3.0f * sigma, low, high);
        const float end = std::clamp(3.0f * sigma, low, high);
        const float step = (end - start) / static_cast<float>(shadow_samples);
        float y = start + step * 0.5f;
        float value = 0.0f;
        for (int sample = 0; sample < shadow_samples; ++sample)
        {
            value += shadow_row(point.x, point.y - y, sigma, radius, half_size) * gaussian(y, sigma) * step;
            y += step;
        }
        return value;
    }

    core::math::vec4 shadow_vertex_parameters(const style_shadow& shadow)
    {
        return core::math::vec4{shadow.inset ? shadow_mode_inset : shadow_mode_outer,
                                shadow_sigma(shadow.blur),
                                shadow.offset_x,
                                shadow.offset_y};
    }

    core::math::vec4 text_effect_parameters(float font_spread, float outline, float blur)
    {
        // A texel holds 128 on the outline and moves by 128 every spread texels, in a byte read as 0 to 1.
        const float field_per_texel = font_spread > 0.0f ? 128.0f / (255.0f * font_spread) : 0.0f;
        return core::math::vec4{text_effect_mode, field_per_texel, std::max(outline, 0.0f), std::max(blur, 0.0f)};
    }
} // namespace rendering_engine::ui
