// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/mesh_lod.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/math.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    lod_view make_lod_view(const camera_proxy* camera, float viewport_height, float error_pixels)
    {
        lod_view view;
        if (camera == nullptr || error_pixels <= 0.0f || viewport_height <= 0.0f)
        {
            return view;
        }
        view.enabled = true;
        view.eye = core::math::vec3{camera->world.m[12], camera->world.m[13], camera->world.m[14]};
        // The projection's vertical scale: cot(fov / 2) for a perspective
        // camera, 2 / height for an orthographic one, whose w row is constant.
        view.perspective = camera->projection.m[11] != 0.0f;
        view.pixels_per_unit = std::fabs(camera->projection.m[5]) * viewport_height * 0.5f;
        view.error_pixels = error_pixels;
        return view;
    }

    uint32_t select_lod(std::span<const assets::mesh_lod> lods,
                        const core::math::aabb& bounds,
                        const core::math::mat4& world,
                        const lod_view& view,
                        uint32_t current)
    {
        if (!view.enabled || lods.size() < 2)
        {
            return 0;
        }
        const auto last = static_cast<uint32_t>(lods.size() - 1);
        current = std::min(current, last);

        // The levels' errors are in object units: scale them by the largest
        // axis of the placement.
        const float scale = std::max({core::math::length(core::math::vec3{world.m[0], world.m[1], world.m[2]}),
                                      core::math::length(core::math::vec3{world.m[4], world.m[5], world.m[6]}),
                                      core::math::length(core::math::vec3{world.m[8], world.m[9], world.m[10]})});
        float pixels_per_error = view.pixels_per_unit * scale;
        if (view.perspective)
        {
            const float radius = core::math::length(bounds.extents());
            const float distance = core::math::length(bounds.center() - view.eye) - radius;
            if (distance <= 0.0f)
            {
                return 0;
            }
            pixels_per_error /= distance;
        }

        const auto coarsest_under = [&](float limit)
        {
            uint32_t level = 0;
            for (uint32_t i = 1; i <= last; ++i)
            {
                if (lods[i].error * pixels_per_error <= limit)
                {
                    level = i;
                }
            }
            return level;
        };
        const uint32_t target = coarsest_under(view.error_pixels);
        if (target <= current)
        {
            return target;
        }
        return std::max(current, coarsest_under(view.error_pixels * (1.0f - view.hysteresis)));
    }
} // namespace rendering_engine
