// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ui_backdrop.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    ui_backdrop_blur_plan plan_ui_backdrop_blur(float blur)
    {
        ui_backdrop_blur_plan plan;
        plan.sigma = std::max(blur * 0.5f, 0.5f);
        plan.taps = std::clamp(static_cast<int>(std::ceil(3.0f * plan.sigma)), 1, ui_backdrop_max_taps);
        return plan;
    }

    float ui_backdrop_weight(int step, float sigma)
    {
        const auto x = static_cast<float>(step);
        return std::exp(-(x * x) / (2.0f * sigma * sigma));
    }

    ui_scissor intersect_scissors(const ui_scissor& a, const ui_scissor& b)
    {
        const int32_t left = std::max(a.x, b.x);
        const int32_t top = std::max(a.y, b.y);
        const int32_t right = std::min(a.x + a.width, b.x + b.width);
        const int32_t bottom = std::min(a.y + a.height, b.y + b.height);
        ui_scissor out;
        out.x = left;
        out.y = top;
        out.width = std::max(right - left, 0);
        out.height = std::max(bottom - top, 0);
        return out;
    }

    ui_scissor
    backdrop_draw_scissor(const ui_backdrop& backdrop, const ui_scissor& clip, uint32_t width, uint32_t height)
    {
        return intersect_scissors(resolve_scissor(backdrop.rect, width, height), clip);
    }

    ui_scissor backdrop_blur_scissor(const ui_scissor& drawn,
                                     const ui_backdrop_blur_plan& plan,
                                     uint32_t composition_width,
                                     uint32_t composition_height,
                                     uint32_t width,
                                     uint32_t height)
    {
        if (drawn.empty() || composition_width == 0 || composition_height == 0)
        {
            return ui_scissor{};
        }
        const float scale_x = static_cast<float>(width) / static_cast<float>(composition_width);
        const float scale_y = static_cast<float>(height) / static_cast<float>(composition_height);
        const auto low_x = static_cast<int32_t>(std::floor(static_cast<float>(drawn.x) * scale_x)) - plan.taps - 1;
        const auto low_y = static_cast<int32_t>(std::floor(static_cast<float>(drawn.y) * scale_y)) - plan.taps - 1;
        const auto high_x =
            static_cast<int32_t>(std::ceil(static_cast<float>(drawn.x + drawn.width) * scale_x)) + plan.taps + 1;
        const auto high_y =
            static_cast<int32_t>(std::ceil(static_cast<float>(drawn.y + drawn.height) * scale_y)) + plan.taps + 1;
        ui_scissor grown;
        grown.x = low_x;
        grown.y = low_y;
        grown.width = high_x - low_x;
        grown.height = high_y - low_y;
        return intersect_scissors(grown, full_scissor(width, height));
    }
} // namespace rendering_engine
