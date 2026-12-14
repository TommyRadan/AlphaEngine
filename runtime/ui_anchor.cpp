// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_anchor.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include <core/math/vec4.hpp>

namespace runtime
{
    namespace math = core::math;

    ui_anchor_projection project_ui_anchor(const math::mat4& view_projection,
                                           const math::vec3& eye,
                                           const math::vec3& point,
                                           const math::vec2& drawable,
                                           const ui_anchor_settings& settings)
    {
        ui_anchor_projection out;
        const math::vec3 offset = point - eye;
        out.distance = std::sqrt(math::dot(offset, offset));
        if (settings.reference_distance > 0.0f)
        {
            const float scale = settings.reference_distance / std::max(out.distance, 1e-4f);
            out.scale = std::clamp(scale, settings.min_scale, std::max(settings.min_scale, settings.max_scale));
        }
        if (settings.max_distance > 0.0f && out.distance > settings.max_distance)
        {
            return out;
        }

        const math::vec4 clip = view_projection * math::vec4{point.x, point.y, point.z, 1.0f};
        const bool behind = clip.w <= 1e-6f;
        if (behind && !settings.clamp_to_edge)
        {
            return out;
        }
        // Behind the camera the projected point is mirrored through the centre; dividing by |w| keeps the side the
        // point lies on.
        const float w = std::max(std::fabs(clip.w), 1e-6f);
        const math::vec2 ndc{clip.x / w, clip.y / w};
        const math::vec2 centre{drawable.x * 0.5f, drawable.y * 0.5f};
        const math::vec2 screen{centre.x + ndc.x * centre.x, centre.y - ndc.y * centre.y};
        out.point = screen;
        out.visible = true;
        if (!settings.clamp_to_edge)
        {
            return out;
        }

        const float margin_x = std::min(settings.edge_margin, centre.x);
        const float margin_y = std::min(settings.edge_margin, centre.y);
        const bool inside = !behind && screen.x >= margin_x && screen.x <= drawable.x - margin_x &&
                            screen.y >= margin_y && screen.y <= drawable.y - margin_y;
        if (inside)
        {
            return out;
        }
        math::vec2 direction{screen.x - centre.x, screen.y - centre.y};
        if (direction.x == 0.0f && direction.y == 0.0f)
        {
            // Straight behind: towards the bottom of the screen.
            direction = math::vec2{0.0f, 1.0f};
        }
        const float half_x = centre.x - margin_x;
        const float half_y = centre.y - margin_y;
        const float reach_x =
            direction.x != 0.0f ? half_x / std::fabs(direction.x) : std::numeric_limits<float>::infinity();
        const float reach_y =
            direction.y != 0.0f ? half_y / std::fabs(direction.y) : std::numeric_limits<float>::infinity();
        // Behind the camera the point is pushed out to the edge even when it projects near the centre.
        const float reach = std::min(reach_x, reach_y);
        out.point = math::vec2{centre.x + direction.x * reach, centre.y + direction.y * reach};
        out.clamped = true;
        return out;
    }

    rendering_engine::ui::affine_2d
    ui_anchor_map(const math::vec2& box, const math::vec2& pivot, const math::vec2& point, float scale)
    {
        rendering_engine::ui::affine_2d map;
        map.a = scale;
        map.d = scale;
        map.tx = point.x - scale * pivot.x * box.x;
        map.ty = point.y - scale * pivot.y * box.y;
        return map;
    }
} // namespace runtime
