// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/screen_space_reflections.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include <rendering_engine/gpu/coordinate_convention.hpp>

namespace rendering_engine
{
    namespace
    {
        // The texel of @p level holding first-level texel coordinate
        // @p texel, clamped to the level's @p level_size texels.
        int level_texel(float texel, uint32_t level, uint32_t level_size) noexcept
        {
            const int whole = static_cast<int>(std::floor(texel));
            return std::clamp(whole >> level, 0, static_cast<int>(level_size) - 1);
        }

        // The parameter at which a ray from @p origin, moving @p delta per
        // unit of it, leaves the cell of @p cell texels holding @p point,
        // along one axis; past 1 when it does not move along that axis.
        float cell_exit(float origin, float delta, float point, float cell) noexcept
        {
            if (delta > 0.0f)
            {
                return ((std::floor(point / cell) + 1.0f) * cell - origin) / delta;
            }
            if (delta < 0.0f)
            {
                return (std::floor(point / cell) * cell - origin) / delta;
            }
            return 2.0f;
        }
    } // namespace

    core::math::vec4 screen_space_reflection_lens(const core::math::mat4& projection) noexcept
    {
        const float* m = projection.data();
        // Column-major: [2][2] is element 10, [3][2] element 14, and [3][3]
        // is 0 for a perspective projection, whose w is the view depth.
        return core::math::vec4{m[10], m[14], m[15] == 0.0f ? 1.0f : 0.0f, 0.0f};
    }

    float screen_space_view_depth(float depth, const core::math::vec4& lens) noexcept
    {
        if (lens.z > 0.5f)
        {
            const float denominator = depth + lens.x;
            return std::abs(denominator) > 1e-12f ? lens.y / denominator : std::numeric_limits<float>::max();
        }
        return lens.x != 0.0f ? (lens.y - depth) / lens.x : 0.0f;
    }

    nearest_depth_levels::nearest_depth_levels(std::span<const float> depths, uint32_t width, uint32_t height)
        : m_width(width), m_height(height)
    {
        if (width == 0 || height == 0 || depths.size() < static_cast<std::size_t>(width) * height)
        {
            return;
        }
        m_levels.emplace_back(depths.begin(), depths.begin() + static_cast<std::ptrdiff_t>(width) * height);
        uint32_t above_width = width;
        uint32_t above_height = height;
        while (above_width > 1 || above_height > 1)
        {
            const uint32_t level_width = std::max(above_width >> 1, 1u);
            const uint32_t level_height = std::max(above_height >> 1, 1u);
            const std::vector<float>& above = m_levels.back();
            std::vector<float> level(static_cast<std::size_t>(level_width) * level_height);
            for (uint32_t y = 0; y < level_height; ++y)
            {
                for (uint32_t x = 0; x < level_width; ++x)
                {
                    // The 2x2 texels above, and the odd row or column out
                    // along the last texel of a row or column.
                    const uint32_t first_x = x * 2;
                    const uint32_t first_y = y * 2;
                    const uint32_t last_x =
                        x == level_width - 1 ? above_width - 1 : std::min(first_x + 1, above_width - 1);
                    const uint32_t last_y =
                        y == level_height - 1 ? above_height - 1 : std::min(first_y + 1, above_height - 1);
                    float nearest = std::numeric_limits<float>::max();
                    for (uint32_t ay = first_y; ay <= last_y; ++ay)
                    {
                        for (uint32_t ax = first_x; ax <= last_x; ++ax)
                        {
                            nearest = std::min(nearest, above[static_cast<std::size_t>(ay) * above_width + ax]);
                        }
                    }
                    level[static_cast<std::size_t>(y) * level_width + x] = nearest;
                }
            }
            m_levels.push_back(std::move(level));
            above_width = level_width;
            above_height = level_height;
        }
    }

    uint32_t nearest_depth_levels::width(uint32_t level) const noexcept
    {
        return std::max(m_width >> level, 1u);
    }

    uint32_t nearest_depth_levels::height(uint32_t level) const noexcept
    {
        return std::max(m_height >> level, 1u);
    }

    float nearest_depth_levels::at(uint32_t level, int x, int y) const noexcept
    {
        if (level >= m_levels.size())
        {
            return std::numeric_limits<float>::max();
        }
        const int level_width = static_cast<int>(width(level));
        const int level_height = static_cast<int>(height(level));
        const int cx = std::clamp(x, 0, level_width - 1);
        const int cy = std::clamp(y, 0, level_height - 1);
        return m_levels[level][static_cast<std::size_t>(cy) * static_cast<std::size_t>(level_width) +
                               static_cast<std::size_t>(cx)];
    }

    bool clip_screen_space_ray(const core::math::vec4& clip_start,
                               const core::math::vec4& clip_end,
                               screen_space_ray& ray) noexcept
    {
        // The near plane is at z = w: a point with z past it lies before the
        // plane.
        const float start_ahead = clip_start.w - clip_start.z;
        if (start_ahead < 0.0f || clip_start.w <= 0.0f)
        {
            return false;
        }
        core::math::vec4 end = clip_end;
        const float end_ahead = end.w - end.z;
        if (end_ahead < 0.0f)
        {
            const float t = start_ahead / (start_ahead - end_ahead);
            end = clip_start + (end - clip_start) * t;
        }
        if (end.w <= 0.0f)
        {
            return false;
        }
        const core::math::vec2 start_uv =
            gpu::ndc_to_texture(core::math::vec2{clip_start.x / clip_start.w, clip_start.y / clip_start.w});
        const core::math::vec2 end_uv = gpu::ndc_to_texture(core::math::vec2{end.x / end.w, end.y / end.w});
        const core::math::vec3 a{start_uv.x, start_uv.y, clip_start.z / clip_start.w};
        const core::math::vec3 b{end_uv.x, end_uv.y, end.z / end.w};
        if (a.x < 0.0f || a.x > 1.0f || a.y < 0.0f || a.y > 1.0f)
        {
            return false;
        }

        // Cut the segment where it leaves the picture; the texture
        // coordinate and the NDC depth both run linearly along it.
        float t_max = 1.0f;
        const float from[2] = {a.x, a.y};
        const float delta[2] = {b.x - a.x, b.y - a.y};
        for (int axis = 0; axis < 2; ++axis)
        {
            if (delta[axis] > 0.0f)
            {
                t_max = std::min(t_max, (1.0f - from[axis]) / delta[axis]);
            }
            else if (delta[axis] < 0.0f)
            {
                t_max = std::min(t_max, -from[axis] / delta[axis]);
            }
        }
        ray.start = a;
        ray.end = core::math::lerp(a, b, t_max);
        return true;
    }

    screen_space_hit trace_screen_space_ray(const nearest_depth_levels& depths,
                                            const screen_space_ray& ray,
                                            const screen_space_trace& trace) noexcept
    {
        screen_space_hit result{};
        if (depths.levels() == 0)
        {
            return result;
        }
        // The ray in texels of the first level: from origin, delta per unit
        // of its parameter.
        const float origin_x = ray.start.x * static_cast<float>(depths.width(0));
        const float origin_y = ray.start.y * static_cast<float>(depths.height(0));
        const float delta_x = (ray.end.x - ray.start.x) * static_cast<float>(depths.width(0));
        const float delta_y = (ray.end.y - ray.start.y) * static_cast<float>(depths.height(0));
        const float length = std::max(std::abs(delta_x), std::abs(delta_y));
        if (length < 1.0f)
        {
            return result;
        }
        // A thousandth of a texel along the ray: how far past a cell's edge
        // a step looks to find the cell it enters.
        const float nudge = 0.001f / length;
        const uint32_t max_level = depths.levels() - 1;

        // Where the ray leaves the cell of @p level it is in just past @p t.
        const auto cell_end = [&](float t, uint32_t level)
        {
            const float cell = static_cast<float>(1u << level);
            const float probe = t + nudge;
            const float exit = std::min(cell_exit(origin_x, delta_x, origin_x + delta_x * probe, cell),
                                        cell_exit(origin_y, delta_y, origin_y + delta_y * probe, cell));
            return std::clamp(exit, probe, 1.0f);
        };
        const auto nearest_in = [&](float t, uint32_t level)
        {
            const float probe = t + nudge;
            return depths.at(level,
                             level_texel(origin_x + delta_x * probe, level, depths.width(level)),
                             level_texel(origin_y + delta_y * probe, level, depths.height(level)));
        };

        // From the edge of the texel the ray starts in, the reflecting
        // surface's own.
        float t = cell_end(0.0f, 0);
        uint32_t level = 0;
        for (uint32_t step = 0; step < trace.max_steps && t < 1.0f; ++step)
        {
            // Every step stays inside one cell of its level, so the cell's
            // nearest depth bounds everything the step passes over.
            const float next = cell_end(t, level);
            const core::math::vec3 from = core::math::lerp(ray.start, ray.end, t);
            const core::math::vec3 to = core::math::lerp(ray.start, ray.end, next);
            const float nearest = nearest_in(t, level);
            const float from_depth = screen_space_view_depth(from.z, trace.lens);
            const float to_depth = screen_space_view_depth(to.z, trace.lens);
            const float farthest_ray = std::max(from_depth, to_depth);
            if (farthest_ray < nearest)
            {
                // Nearer than everything in the cell: nothing to meet.
                t = next;
                level = std::min(level + 1, max_level);
                continue;
            }
            if (level > 0)
            {
                --level;
                continue;
            }
            // One texel: a hit when the ray passes behind its depth by more
            // than the self bias and comes within the thickness of it.
            const float bias = std::min(nearest * screen_space_reflection_self_bias, trace.thickness * 0.5f);
            const float nearest_ray = std::min(from_depth, to_depth);
            if (farthest_ray >= nearest + bias && nearest_ray <= nearest + trace.thickness)
            {
                const float span = to_depth - from_depth;
                const float f = span != 0.0f ? std::clamp((nearest - from_depth) / span, 0.0f, 1.0f) : 0.0f;
                const core::math::vec3 at = core::math::lerp(from, to, f);
                result.hit = true;
                result.uv = core::math::vec2{at.x, at.y};
                result.distance = (t + (next - t) * f) * length;
                return result;
            }
            t = next;
            if (to_depth < nearest)
            {
                level = std::min(1u, max_level);
            }
        }
        return result;
    }

    float screen_space_reflection_mip(float roughness, float distance, uint32_t levels) noexcept
    {
        const float spread = std::max(roughness * roughness * distance, 1.0f);
        const float top = static_cast<float>(std::max(levels, 1u) - 1u);
        return std::clamp(std::log2(spread), 0.0f, top);
    }

    float screen_space_reflection_confidence(const core::math::vec2& uv, float roughness, float max_roughness) noexcept
    {
        if (max_roughness <= 0.0f)
        {
            return 0.0f;
        }
        const float edge_x = std::min(uv.x, 1.0f - uv.x) / screen_space_reflection_edge_fade;
        const float edge_y = std::min(uv.y, 1.0f - uv.y) / screen_space_reflection_edge_fade;
        const float edge = std::clamp(edge_x, 0.0f, 1.0f) * std::clamp(edge_y, 0.0f, 1.0f);
        const float rough = std::clamp(
            (max_roughness - roughness) / (max_roughness * screen_space_reflection_roughness_fade), 0.0f, 1.0f);
        return edge * rough;
    }

    gpu_screen_space_reflection_params
    pack_screen_space_reflection_params(const screen_space_reflection_settings& settings,
                                        bool valid,
                                        uint32_t levels,
                                        uint32_t width,
                                        uint32_t height,
                                        const core::math::vec4& lens) noexcept
    {
        gpu_screen_space_reflection_params params{};
        params.trace = core::math::vec4{std::max(settings.max_distance, 0.0f),
                                        std::max(settings.thickness, 0.0f),
                                        std::max(settings.max_roughness, 0.0f),
                                        static_cast<float>(std::max(settings.max_steps, 0))};
        params.history = core::math::vec4{
            valid ? 1.0f : 0.0f, static_cast<float>(levels), static_cast<float>(width), static_cast<float>(height)};
        params.lens = lens;
        return params;
    }
} // namespace rendering_engine
