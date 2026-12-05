// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/lightmap_bake.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>

#include <core/math/half.hpp>
#include <core/math/math.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        float edge(const math::vec2& a, const math::vec2& b, const math::vec2& p)
        {
            return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        }

        // One level's light and weight per texel, row by row.
        struct level_texels
        {
            uint32_t size{0};
            std::vector<math::vec3> light;
            std::vector<float> coverage;
            std::vector<float> weight;
        };

        half_float_level to_half(const level_texels& level)
        {
            half_float_level out;
            out.size = level.size;
            out.texels.resize(level.light.size() * 4);
            for (std::size_t i = 0; i < level.light.size(); ++i)
            {
                out.texels[i * 4 + 0] = math::float_to_half(level.light[i].x);
                out.texels[i * 4 + 1] = math::float_to_half(level.light[i].y);
                out.texels[i * 4 + 2] = math::float_to_half(level.light[i].z);
                out.texels[i * 4 + 3] = math::float_to_half(level.coverage[i]);
            }
            return out;
        }
    } // namespace

    lightmap_layout pack_lightmap_charts(std::span<const float> surface_areas,
                                         const lightmap_layout_options& options,
                                         std::span<const uint32_t> unwrap_sizes)
    {
        lightmap_layout layout;
        layout.charts.resize(surface_areas.size());
        if (surface_areas.empty() || options.resolution == 0)
        {
            return layout;
        }
        const uint32_t resolution = options.resolution;
        const uint32_t padding = std::min(options.padding, resolution / 4);
        const uint32_t largest = resolution - 2 * padding;
        for (std::size_t mesh = 0; mesh < surface_areas.size(); ++mesh)
        {
            // A surface area that is not a finite number sizes nothing.
            const float area = std::isfinite(surface_areas[mesh]) ? std::max(surface_areas[mesh], 0.0f) : 0.0f;
            const float wanted = std::ceil(std::sqrt(area) * options.texels_per_unit);
            const auto side = static_cast<uint32_t>(std::clamp(wanted, 1.0f, static_cast<float>(largest)));
            const uint32_t unwrapped = mesh < unwrap_sizes.size() ? unwrap_sizes[mesh] : 0;
            const uint32_t floor = std::max(options.min_chart, unwrapped);
            layout.charts[mesh].size = std::clamp(side, std::min(floor, largest), largest);
        }
        // Largest first, the earlier mesh first among equals, row by row.
        std::vector<std::size_t> order(surface_areas.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::stable_sort(order.begin(),
                         order.end(),
                         [&](std::size_t a, std::size_t b) { return layout.charts[a].size > layout.charts[b].size; });
        uint32_t lightmap = 0;
        uint32_t x = padding;
        uint32_t y = padding;
        uint32_t row = 0;
        for (const std::size_t mesh : order)
        {
            lightmap_chart& chart = layout.charts[mesh];
            if (x + chart.size + padding > resolution)
            {
                x = padding;
                y += row + padding;
                row = 0;
            }
            if (y + chart.size + padding > resolution)
            {
                ++lightmap;
                x = padding;
                y = padding;
                row = 0;
            }
            chart.lightmap = lightmap;
            chart.x = x;
            chart.y = y;
            const float scale = static_cast<float>(chart.size) / static_cast<float>(resolution);
            chart.scale_offset = math::vec4{scale,
                                            scale,
                                            static_cast<float>(x) / static_cast<float>(resolution),
                                            static_cast<float>(y) / static_cast<float>(resolution)};
            x += chart.size + padding;
            row = std::max(row, chart.size);
        }
        layout.lightmap_count = lightmap + 1;
        return layout;
    }

    std::vector<lightmap_texel> rasterize_lightmap_texels(std::span<const lightmap_bake_mesh> meshes,
                                                          const lightmap_layout& layout,
                                                          uint32_t resolution)
    {
        const std::size_t page = static_cast<std::size_t>(resolution) * resolution;
        std::vector<char> claimed(page * layout.lightmap_count, 0);
        std::vector<lightmap_texel> found;
        const float res = static_cast<float>(resolution);
        for (std::size_t mesh_index = 0; mesh_index < meshes.size() && mesh_index < layout.charts.size(); ++mesh_index)
        {
            const lightmap_bake_mesh& mesh = meshes[mesh_index];
            const lightmap_chart& chart = layout.charts[mesh_index];
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            {
                const uint32_t corner[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
                if (corner[0] >= mesh.lightmap_uvs.size() || corner[1] >= mesh.lightmap_uvs.size() ||
                    corner[2] >= mesh.lightmap_uvs.size())
                {
                    continue;
                }
                math::vec2 uv[3];
                for (int c = 0; c < 3; ++c)
                {
                    const math::vec2 source = mesh.lightmap_uvs[corner[c]];
                    uv[c] = math::vec2{(source.x * chart.scale_offset.x + chart.scale_offset.z) * res,
                                       (source.y * chart.scale_offset.y + chart.scale_offset.w) * res};
                }
                // A degenerate triangle, or one whose UVs are not finite,
                // covers nothing (and must not reach the casts below).
                const float area = edge(uv[0], uv[1], uv[2]);
                if (!(std::fabs(area) > 0.0f) || !std::isfinite(area))
                {
                    continue;
                }
                const float min_x = std::min({uv[0].x, uv[1].x, uv[2].x});
                const float max_x = std::max({uv[0].x, uv[1].x, uv[2].x});
                const float min_y = std::min({uv[0].y, uv[1].y, uv[2].y});
                const float max_y = std::max({uv[0].y, uv[1].y, uv[2].y});
                const auto first_x = static_cast<uint32_t>(std::clamp(std::floor(min_x), 0.0f, res - 1.0f));
                const auto last_x = static_cast<uint32_t>(std::clamp(std::floor(max_x), 0.0f, res - 1.0f));
                const auto first_y = static_cast<uint32_t>(std::clamp(std::floor(min_y), 0.0f, res - 1.0f));
                const auto last_y = static_cast<uint32_t>(std::clamp(std::floor(max_y), 0.0f, res - 1.0f));
                for (uint32_t y = first_y; y <= last_y; ++y)
                {
                    for (uint32_t x = first_x; x <= last_x; ++x)
                    {
                        const math::vec2 centre{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                        const float w0 = edge(uv[1], uv[2], centre) / area;
                        const float w1 = edge(uv[2], uv[0], centre) / area;
                        const float w2 = edge(uv[0], uv[1], centre) / area;
                        constexpr float inside = -1e-5f;
                        if (w0 < inside || w1 < inside || w2 < inside)
                        {
                            continue;
                        }
                        char& owner = claimed[chart.lightmap * page + static_cast<std::size_t>(y) * resolution + x];
                        if (owner != 0)
                        {
                            continue;
                        }
                        owner = 1;
                        lightmap_texel texel;
                        texel.lightmap = chart.lightmap;
                        texel.x = x;
                        texel.y = y;
                        texel.position = mesh.positions[corner[0]] * w0 + mesh.positions[corner[1]] * w1 +
                                         mesh.positions[corner[2]] * w2;
                        const math::vec3 normal =
                            mesh.normals[corner[0]] * w0 + mesh.normals[corner[1]] * w1 + mesh.normals[corner[2]] * w2;
                        const float length = math::length(normal);
                        texel.normal = length > 0.0f ? normal / length : math::vec3{0.0f, 0.0f, 1.0f};
                        found.push_back(texel);
                    }
                }
            }
        }
        std::stable_sort(found.begin(),
                         found.end(),
                         [](const lightmap_texel& a, const lightmap_texel& b)
                         {
                             if (a.lightmap != b.lightmap)
                             {
                                 return a.lightmap < b.lightmap;
                             }
                             return a.y != b.y ? a.y < b.y : a.x < b.x;
                         });
        return found;
    }

    lightmap finish_lightmap(uint32_t resolution,
                             std::span<const lightmap_texel> texels,
                             std::span<const core::math::vec3> light,
                             const lightmap_finish_options& options)
    {
        const std::size_t count = static_cast<std::size_t>(resolution) * resolution;
        std::vector<math::vec3> traced(count, math::vec3{0.0f});
        std::vector<math::vec3> normals(count, math::vec3{0.0f});
        std::vector<char> covered(count, 0);
        for (std::size_t i = 0; i < texels.size() && i < light.size(); ++i)
        {
            const std::size_t at = static_cast<std::size_t>(texels[i].y) * resolution + texels[i].x;
            traced[at] = light[i];
            normals[at] = texels[i].normal;
            covered[at] = 1;
        }

        // The denoise: each covered texel averaged with the covered texels
        // around it that face its way, so light does not bleed across a
        // crease or onto a chart that faces elsewhere.
        level_texels base;
        base.size = resolution;
        base.light.assign(count, math::vec3{0.0f});
        base.coverage.assign(count, 0.0f);
        base.weight.assign(count, 0.0f);
        const auto radius = static_cast<int>(options.denoise_radius);
        const auto side = static_cast<int>(resolution);
        for (int y = 0; y < side; ++y)
        {
            for (int x = 0; x < side; ++x)
            {
                const std::size_t at = static_cast<std::size_t>(y) * resolution + static_cast<std::size_t>(x);
                if (covered[at] == 0)
                {
                    continue;
                }
                math::vec3 sum{0.0f};
                float total = 0.0f;
                for (int dy = -radius; dy <= radius; ++dy)
                {
                    for (int dx = -radius; dx <= radius; ++dx)
                    {
                        const int nx = x + dx;
                        const int ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= side || ny >= side)
                        {
                            continue;
                        }
                        const std::size_t near =
                            static_cast<std::size_t>(ny) * resolution + static_cast<std::size_t>(nx);
                        if (covered[near] == 0)
                        {
                            continue;
                        }
                        const float facing = std::max(math::dot(normals[at], normals[near]), 0.0f);
                        const float weight = facing * facing * facing * facing;
                        sum += traced[near] * weight;
                        total += weight;
                    }
                }
                base.light[at] = total > 0.0f ? sum / total : traced[at];
                base.coverage[at] = 1.0f;
                base.weight[at] = 1.0f;
            }
        }

        // The dilation: the empty texels next to lit ones take their average,
        // ring by ring, so filtering at a chart's edge reads its own light.
        std::vector<char> filled(covered);
        for (uint32_t ring = 0; ring < options.dilation; ++ring)
        {
            std::vector<char> next = filled;
            for (int y = 0; y < side; ++y)
            {
                for (int x = 0; x < side; ++x)
                {
                    const std::size_t at = static_cast<std::size_t>(y) * resolution + static_cast<std::size_t>(x);
                    if (filled[at] != 0)
                    {
                        continue;
                    }
                    math::vec3 sum{0.0f};
                    int found = 0;
                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            const int nx = x + dx;
                            const int ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= side || ny >= side)
                            {
                                continue;
                            }
                            const std::size_t near =
                                static_cast<std::size_t>(ny) * resolution + static_cast<std::size_t>(nx);
                            if (filled[near] != 0)
                            {
                                sum += base.light[near];
                                ++found;
                            }
                        }
                    }
                    if (found > 0)
                    {
                        base.light[at] = sum / static_cast<float>(found);
                        // A grown texel weighs little in the levels below.
                        base.weight[at] = 0.01f;
                        next[at] = 1;
                    }
                }
            }
            filled = std::move(next);
        }

        // The levels: each texel the weighted average of the four above it.
        lightmap result;
        result.levels.push_back(to_half(base));
        level_texels above = std::move(base);
        while (above.size > 1)
        {
            level_texels level;
            level.size = above.size / 2;
            const std::size_t texel_count = static_cast<std::size_t>(level.size) * level.size;
            level.light.assign(texel_count, math::vec3{0.0f});
            level.coverage.assign(texel_count, 0.0f);
            level.weight.assign(texel_count, 0.0f);
            for (uint32_t y = 0; y < level.size; ++y)
            {
                for (uint32_t x = 0; x < level.size; ++x)
                {
                    math::vec3 sum{0.0f};
                    float total = 0.0f;
                    float coverage = 0.0f;
                    for (uint32_t dy = 0; dy < 2; ++dy)
                    {
                        for (uint32_t dx = 0; dx < 2; ++dx)
                        {
                            const std::size_t from = static_cast<std::size_t>(y * 2 + dy) * above.size + (x * 2 + dx);
                            sum += above.light[from] * above.weight[from];
                            total += above.weight[from];
                            coverage += above.coverage[from];
                        }
                    }
                    const std::size_t at = static_cast<std::size_t>(y) * level.size + x;
                    level.light[at] = total > 0.0f ? sum / total : math::vec3{0.0f};
                    level.coverage[at] = coverage * 0.25f;
                    level.weight[at] = total * 0.25f;
                }
            }
            result.levels.push_back(to_half(level));
            above = std::move(level);
        }
        return result;
    }
} // namespace assets
