// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/mask.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine::ui
{
    float mask_alpha::at(core::math::vec2 uv) const
    {
        if (width == 0 || height == 0 || uv.x < 0.0f || uv.y < 0.0f || uv.x > 1.0f || uv.y > 1.0f ||
            alpha.size() < static_cast<std::size_t>(width) * height)
        {
            return 0.0f;
        }
        const auto x = std::min(static_cast<std::uint32_t>(uv.x * static_cast<float>(width)), width - 1);
        const auto y = std::min(static_cast<std::uint32_t>(uv.y * static_cast<float>(height)), height - 1);
        return static_cast<float>(alpha[static_cast<std::size_t>(y) * width + x]) / 255.0f;
    }

    ui_mask to_ui_mask(const element_mask& mask)
    {
        ui_mask out;
        out.rect = mask.rect.as_clip();
        out.radius = std::max(mask.radius, 0.0f);
        out.image = mask.image;
        return out;
    }

    float rounded_mask_coverage(core::math::vec2 point, core::math::vec2 min, core::math::vec2 max, float radius)
    {
        const core::math::vec2 center = (min + max) * 0.5f;
        const core::math::vec2 half{std::abs(max.x - min.x) * 0.5f, std::abs(max.y - min.y) * 0.5f};
        radius = std::clamp(radius, 0.0f, std::min(half.x, half.y));
        const float qx = std::abs(point.x - center.x) - half.x + radius;
        const float qy = std::abs(point.y - center.y) - half.y + radius;
        const float outside =
            std::sqrt(std::max(qx, 0.0f) * std::max(qx, 0.0f) + std::max(qy, 0.0f) * std::max(qy, 0.0f));
        const float distance = outside + std::min(std::max(qx, qy), 0.0f) - radius;
        return std::clamp(0.5f - distance, 0.0f, 1.0f);
    }

    bool mask_contains(const element_mask& mask, const rect& drawable, core::math::vec2 point)
    {
        layout_rect upright = mask.rect;
        upright.rotation = 0.0f;
        const rect placed = upright.resolve(drawable);
        if (rounded_mask_coverage(point, placed.min, placed.max, mask.radius) < 0.5f)
        {
            return false;
        }
        if (mask.alpha == nullptr)
        {
            return true;
        }
        const core::math::vec2 extent = placed.max - placed.min;
        if (extent.x <= 0.0f || extent.y <= 0.0f)
        {
            return false;
        }
        return mask.alpha->at((point - placed.min) / extent) >= 0.5f;
    }
} // namespace rendering_engine::ui
