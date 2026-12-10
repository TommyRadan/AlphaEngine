// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/widget_transform.hpp>

#include <cmath>

#include <rendering_engine/ui/layout_rect.hpp>

namespace rendering_engine::ui
{
    affine_2d affine_2d::operator*(const affine_2d& first) const
    {
        affine_2d out;
        out.a = a * first.a + c * first.b;
        out.b = b * first.a + d * first.b;
        out.c = a * first.c + c * first.d;
        out.d = b * first.c + d * first.d;
        out.tx = a * first.tx + c * first.ty + tx;
        out.ty = b * first.tx + d * first.ty + ty;
        return out;
    }

    affine_2d widget_transform(const computed_style& style, const core::math::vec2& pivot, float scale)
    {
        if (style.translate_x == 0.0f && style.translate_y == 0.0f && style.scale_x == 1.0f && style.scale_y == 1.0f &&
            style.rotate == 0.0f)
        {
            return affine_2d{};
        }
        // Scaled and turned about the pivot, then moved: T(pivot + translate) R S T(-pivot).
        const float cosine = std::cos(style.rotate);
        const float sine = std::sin(style.rotate);
        affine_2d out;
        out.a = cosine * style.scale_x;
        out.b = sine * style.scale_x;
        out.c = -sine * style.scale_y;
        out.d = cosine * style.scale_y;
        const core::math::vec2 moved{pivot.x + style.translate_x * scale, pivot.y + style.translate_y * scale};
        out.tx = moved.x - (out.a * pivot.x + out.c * pivot.y);
        out.ty = moved.y - (out.b * pivot.x + out.d * pivot.y);
        return out;
    }

    layout_rect transform_rect(const layout_rect& rect, const affine_2d& transform, const core::math::vec2& drawable)
    {
        const ui::rect parent = drawable_rect(drawable);
        const core::math::vec2 pivot = rect.resolved_pivot(parent);
        const core::math::vec2 size = rect.resolved_size(parent);
        const float scale_x = std::sqrt(transform.a * transform.a + transform.b * transform.b);
        const float scale_y = std::sqrt(transform.c * transform.c + transform.d * transform.d);
        layout_rect out = rect;
        out.anchor_min = core::math::vec2{0.0f, 0.0f};
        out.anchor_max = core::math::vec2{0.0f, 0.0f};
        out.position = transform.apply(pivot);
        out.size = core::math::vec2{size.x * scale_x, size.y * scale_y};
        out.rotation = rect.rotation + std::atan2(transform.b, transform.a);
        return out;
    }

    void apply_widget_transforms(std::vector<placed_widget>& placed,
                                 const core::math::vec2& drawable,
                                 float scale,
                                 std::vector<affine_2d>* transforms)
    {
        const ui::rect parent_rect = drawable_rect(drawable);
        std::vector<affine_2d> composed(placed.size());
        for (std::size_t index = 0; index < placed.size(); ++index)
        {
            placed_widget& widget = placed[index];
            const affine_2d inherited =
                widget.parent != placed_widget::npos && widget.parent < index ? composed[widget.parent] : affine_2d{};
            const affine_2d own = widget_transform(widget.style, widget.rect.resolved_pivot(parent_rect), scale);
            composed[index] = own.is_identity() ? inherited : inherited * own;
            if (composed[index].is_identity())
            {
                continue;
            }
            widget.rect = transform_rect(widget.rect, composed[index], drawable);
            if (widget.clip)
            {
                widget.clip = transform_rect(*widget.clip, composed[index], drawable);
            }
        }
        if (transforms != nullptr)
        {
            *transforms = std::move(composed);
        }
    }
} // namespace rendering_engine::ui
