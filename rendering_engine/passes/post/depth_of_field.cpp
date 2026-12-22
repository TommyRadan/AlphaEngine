// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/depth_of_field.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace
{
    // Millimetres in a world unit (a metre): the focal length is given in
    // millimetres, the focus distance in world units.
    constexpr float millimetres_per_unit = 1000.0f;

    // The nearest the focus may come to the focal length, as a factor of it:
    // a lens cannot focus closer than its focal length.
    constexpr float min_focus_over_focal_length = 1.01f;

    // Element (row, column) of a column-major matrix.
    constexpr float element(const core::math::mat4& m, int row, int column) noexcept
    {
        return m.m[(column * 4) + row];
    }
} // namespace

namespace rendering_engine
{
    uint32_t depth_of_field_rings_for(depth_of_field_quality quality) noexcept
    {
        switch (quality)
        {
        case depth_of_field_quality::low:
            return 2;
        case depth_of_field_quality::medium:
            return 3;
        case depth_of_field_quality::high:
            return 4;
        }
        return 3;
    }

    float bokeh_edge_distance(float angle, int32_t blade_count, float rotation) noexcept
    {
        if (blade_count < 3)
        {
            return 1.0f;
        }
        const float sector = core::math::two_pi / static_cast<float>(blade_count);
        const float half_sector = 0.5f * sector;
        // The angle from the middle of the edge the direction meets, in
        // [-half_sector, half_sector): the corners sit at rotation + i sector.
        float from_corner = std::fmod(angle - rotation, sector);
        if (from_corner < 0.0f)
        {
            from_corner += sector;
        }
        return std::cos(half_sector) / std::cos(from_corner - half_sector);
    }

    std::vector<bokeh_tap> bokeh_kernel(uint32_t rings, int32_t blade_count, float rotation)
    {
        rings = std::clamp(rings, 1u, depth_of_field_max_rings);
        std::vector<bokeh_tap> kernel;
        kernel.reserve(depth_of_field_tap_count(rings));
        kernel.push_back(bokeh_tap{});
        for (uint32_t ring = 1; ring <= rings; ++ring)
        {
            const uint32_t count = 8 * ring;
            const float radius = static_cast<float>(ring) / static_cast<float>(rings);
            const float stagger = (ring % 2) == 0 ? 0.0f : 0.5f;
            for (uint32_t i = 0; i < count; ++i)
            {
                const float angle =
                    rotation + ((static_cast<float>(i) + stagger) * core::math::two_pi / static_cast<float>(count));
                const float reach = radius * bokeh_edge_distance(angle, blade_count, rotation);
                // The aperture's point at the angle, in image space (y down),
                // mirrored through the centre: the tap points toward the
                // point whose blur reaches the pixel.
                kernel.push_back(bokeh_tap{-reach * std::cos(angle), reach * std::sin(angle), radius});
            }
        }
        return kernel;
    }

    bool depth_of_field_perspective(const core::math::mat4& projection) noexcept
    {
        return element(projection, 3, 0) == 0.0f && element(projection, 3, 1) == 0.0f &&
               element(projection, 3, 2) == -1.0f && element(projection, 3, 3) == 0.0f &&
               element(projection, 1, 1) > 0.0f;
    }

    circle_of_confusion
    depth_of_field_circle(const lens_settings& lens, const core::math::mat4& projection, uint32_t image_height) noexcept
    {
        const float focal_length = lens.focal_length / millimetres_per_unit;
        const float focus = std::max(lens.focus_distance, focal_length * min_focus_over_focal_length);
        // 1 / tan(fov / 2): the perspective's vertical scale.
        const float vertical_scale = element(projection, 1, 1);
        circle_of_confusion circle{};
        circle.focus_distance = focus;
        circle.scale = focal_length * static_cast<float>(image_height) * vertical_scale /
                       (4.0f * lens.aperture * (focus - focal_length));
        return circle;
    }

    float depth_of_field_view_depth(const core::math::mat4& projection, float depth) noexcept
    {
        // The window depth of a point at the view depth v is
        // (P22 (-v) + P23) / v, solved for v; the sum is 0 on a far plane at
        // infinity.
        return element(projection, 2, 3) / std::max(depth + element(projection, 2, 2), 1e-12f);
    }

    bool depth_of_field_active(const depth_of_field_settings& settings,
                               const lens_settings& lens,
                               const core::math::mat4& projection) noexcept
    {
        return settings.enabled && lens.depth_of_field && lens.aperture > 0.0f && lens.focal_length > 0.0f &&
               lens.focus_distance > 0.0f && depth_of_field_perspective(projection);
    }

    uint32_t depth_of_field_tile_reach(float max_radius) noexcept
    {
        const float tiles = std::ceil(std::max(max_radius, 1.0f) / static_cast<float>(depth_of_field_tile_size));
        return std::min(static_cast<uint32_t>(tiles), depth_of_field_max_tile_reach);
    }

    depth_of_field_frame plan_depth_of_field(const depth_of_field_settings& settings,
                                             const lens_settings& lens,
                                             const core::math::mat4& projection,
                                             uint32_t image_height)
    {
        depth_of_field_frame frame{};
        // Half-resolution pixels: half of the image's.
        frame.circle = depth_of_field_circle(lens, projection, image_height);
        frame.circle.scale *= 0.5f;
        const float max_radius = std::clamp(
            settings.max_radius, depth_of_field_settings::min_max_radius, depth_of_field_settings::max_max_radius);
        frame.max_radius = max_radius * static_cast<float>(image_height) * 0.5f;
        frame.kernel = bokeh_kernel(depth_of_field_rings_for(settings.quality), lens.blade_count, lens.blade_rotation);
        frame.depth_offset = element(projection, 2, 2);
        frame.depth_scale = element(projection, 2, 3);
        frame.tile_reach = depth_of_field_tile_reach(frame.max_radius);
        return frame;
    }

    std::array<float, depth_of_field_params_floats> pack_depth_of_field_params(const depth_of_field_frame& frame)
    {
        std::array<float, depth_of_field_params_floats> params{};
        const std::size_t taps = std::min<std::size_t>(frame.kernel.size(), depth_of_field_max_taps);
        params[0] = frame.circle.scale;
        params[1] = frame.circle.focus_distance;
        params[2] = frame.max_radius;
        params[3] = static_cast<float>(taps);
        params[4] = frame.depth_offset;
        params[5] = frame.depth_scale;
        params[6] = static_cast<float>(frame.tile_reach);
        for (std::size_t i = 0; i < taps; ++i)
        {
            float* tap = params.data() + 8 + (4 * i);
            tap[0] = frame.kernel[i].x;
            tap[1] = frame.kernel[i].y;
            tap[2] = frame.kernel[i].radius;
        }
        return params;
    }
} // namespace rendering_engine
