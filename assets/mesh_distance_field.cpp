// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/mesh_distance_field.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <tuple>

#include <assets/bvh.hpp>
#include <assets/mesh_data.hpp>
#include <core/math/math.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        // Three ray directions no axis-aligned or diagonal edge lies along,
        // so a ray seldom grazes an edge or a corner of the surface.
        const std::array<math::vec3, 3> parity_rays{math::normalize(math::vec3{0.3113f, 0.8297f, 0.4632f}),
                                                    math::normalize(math::vec3{-0.7071f, 0.2311f, 0.6683f}),
                                                    math::normalize(math::vec3{0.5179f, -0.6143f, -0.5953f})};

        // Whether @p point lies inside the surface: at least two of the
        // three rays cross it an odd number of times.
        bool inside(const bvh& tree, std::span<const bvh_triangle> triangles, const math::vec3& point)
        {
            uint32_t odd = 0;
            for (std::size_t ray = 0; ray < parity_rays.size(); ++ray)
            {
                if (count_bvh_crossings(tree, triangles, point, parity_rays[ray]) % 2 == 1)
                {
                    ++odd;
                }
                // Two rays that agree decide it.
                const auto left = static_cast<uint32_t>(parity_rays.size() - ray - 1);
                if (odd >= 2 || odd + left < 2)
                {
                    break;
                }
            }
            return odd >= 2;
        }

        // Whether corner list @p a sorts before @p b, comparing their
        // coordinates in order.
        bool corners_less(const math::vec3& a, const math::vec3& b)
        {
            return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
        }

        // @p t turned so its least corner comes first, its winding kept.
        bvh_triangle canonical(const bvh_triangle& t)
        {
            if (corners_less(t.b, t.a) && !corners_less(t.c, t.b))
            {
                return bvh_triangle{t.b, t.c, t.a};
            }
            if (corners_less(t.c, t.a) && corners_less(t.c, t.b))
            {
                return bvh_triangle{t.c, t.a, t.b};
            }
            return t;
        }

        bool triangles_less(const bvh_triangle& l, const bvh_triangle& r)
        {
            return std::tie(l.a.x, l.a.y, l.a.z, l.b.x, l.b.y, l.b.z, l.c.x, l.c.y, l.c.z) <
                   std::tie(r.a.x, r.a.y, r.a.z, r.b.x, r.b.y, r.b.z, r.c.x, r.c.y, r.c.z);
        }

        math::vec3 position_of(const mesh_data& mesh, uint32_t vertex)
        {
            math::vec3 position{};
            std::memcpy(&position,
                        mesh.vertex_bytes.data() + static_cast<std::size_t>(vertex) * mesh.vertex_stride,
                        sizeof(position));
            return position;
        }
    } // namespace

    core::math::aabb mesh_distance_field::grid_bounds() const noexcept
    {
        const std::array<uint32_t, 3> counts = sample_counts();
        const math::vec3 span{static_cast<float>(counts[0] - 1) * voxel_size,
                              static_cast<float>(counts[1] - 1) * voxel_size,
                              static_cast<float>(counts[2] - 1) * voxel_size};
        return core::math::aabb{origin, origin + span};
    }

    float mesh_distance_field::sample(uint32_t x, uint32_t y, uint32_t z) const noexcept
    {
        // The brick a sample on a shared border falls in is the one it
        // starts; the last sample of the grid belongs to the last brick.
        const auto brick_of = [](uint32_t s, uint32_t count)
        { return std::min(s / distance_field_brick_cells, count - 1); };
        const uint32_t bx = brick_of(x, bricks[0]);
        const uint32_t by = brick_of(y, bricks[1]);
        const uint32_t bz = brick_of(z, bricks[2]);
        const uint32_t entry = brick_table[(static_cast<std::size_t>(bz) * bricks[1] + by) * bricks[0] + bx];
        if ((entry & distance_field_uniform_brick) != 0)
        {
            return dequantize_distance(static_cast<uint8_t>(entry & 0xffu), band);
        }
        const uint32_t lx = x - bx * distance_field_brick_cells;
        const uint32_t ly = y - by * distance_field_brick_cells;
        const uint32_t lz = z - bz * distance_field_brick_cells;
        const std::size_t at =
            static_cast<std::size_t>(entry) * distance_field_brick_size +
            (static_cast<std::size_t>(lz) * distance_field_brick_samples + ly) * distance_field_brick_samples + lx;
        return dequantize_distance(samples[at], band);
    }

    float mesh_distance_field::distance_at(const core::math::vec3& point) const noexcept
    {
        if (empty() || !(voxel_size > 0.0f))
        {
            return band;
        }
        const core::math::aabb box = grid_bounds();
        const math::vec3 clamped{std::clamp(point.x, box.min.x, box.max.x),
                                 std::clamp(point.y, box.min.y, box.max.y),
                                 std::clamp(point.z, box.min.z, box.max.z)};
        const math::vec3 outside = point - clamped;
        const std::array<uint32_t, 3> counts = sample_counts();
        const math::vec3 cell = (clamped - origin) / voxel_size;
        std::array<uint32_t, 3> low{};
        std::array<float, 3> weight{};
        const std::array<float, 3> at{cell.x, cell.y, cell.z};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const float floor = std::floor(at[axis]);
            low[axis] = std::min(static_cast<uint32_t>(std::max(floor, 0.0f)), counts[axis] - 2);
            weight[axis] = std::clamp(at[axis] - static_cast<float>(low[axis]), 0.0f, 1.0f);
        }
        float result = 0.0f;
        for (uint32_t corner = 0; corner < 8; ++corner)
        {
            const uint32_t dx = corner & 1u;
            const uint32_t dy = (corner >> 1u) & 1u;
            const uint32_t dz = (corner >> 2u) & 1u;
            const float w = (dx != 0 ? weight[0] : 1.0f - weight[0]) * (dy != 0 ? weight[1] : 1.0f - weight[1]) *
                            (dz != 0 ? weight[2] : 1.0f - weight[2]);
            result += w * sample(low[0] + dx, low[1] + dy, low[2] + dz);
        }
        return result + math::length(outside);
    }

    uint8_t quantize_distance(float distance, float band) noexcept
    {
        if (!(band > 0.0f) || std::isnan(distance))
        {
            return 255;
        }
        const float unit = std::clamp(distance / band, -1.0f, 1.0f) * 0.5f + 0.5f;
        return static_cast<uint8_t>(std::lround(unit * 255.0f));
    }

    float dequantize_distance(uint8_t value, float band) noexcept
    {
        return (static_cast<float>(value) / 255.0f * 2.0f - 1.0f) * band;
    }

    std::size_t full_level_index_count(const mesh_data& mesh) noexcept
    {
        if (!mesh.lods.empty())
        {
            return std::min<std::size_t>(mesh.lods.front().index_count, mesh.indices.size());
        }
        if (!mesh.clusters.empty())
        {
            std::size_t end = 0;
            for (const mesh_cluster& cluster : mesh.clusters)
            {
                end = std::max<std::size_t>(end, static_cast<std::size_t>(cluster.first_index) + cluster.index_count);
            }
            return std::min(end, mesh.indices.size());
        }
        return mesh.indices.size();
    }

    std::optional<mesh_distance_field> build_distance_field(std::span<const bvh_triangle> input,
                                                            const core::math::aabb& bounds,
                                                            const distance_field_options& options)
    {
        if (input.empty() || !(options.voxels_per_unit > 0.0f) || options.max_samples < 2)
        {
            return std::nullopt;
        }
        const math::vec3 extent = bounds.max - bounds.min;
        if (!(extent.x >= 0.0f && extent.y >= 0.0f && extent.z >= 0.0f) ||
            !std::isfinite(extent.x + extent.y + extent.z))
        {
            return std::nullopt;
        }

        // The triangles in one order, whatever the indices' order.
        std::vector<bvh_triangle> triangles;
        triangles.reserve(input.size());
        for (const bvh_triangle& t : input)
        {
            triangles.push_back(canonical(t));
        }
        std::sort(triangles.begin(), triangles.end(), triangles_less);
        const bvh tree = build_bvh(triangles);
        if (tree.nodes.empty())
        {
            return std::nullopt;
        }

        // The voxel: the density's, grown until the longest axis, with its
        // margins, fits the samples allowed, and with the bricks rounding up.
        const float longest = std::max({extent.x, extent.y, extent.z});
        const auto band_voxels = static_cast<float>(options.band_voxels);
        const float cells_allowed = static_cast<float>(options.max_samples - 1) - 2.0f * band_voxels;
        float voxel = 1.0f / options.voxels_per_unit;
        if (cells_allowed > 0.0f)
        {
            voxel = std::max(voxel, longest / cells_allowed);
        }
        if (!(voxel > 0.0f))
        {
            voxel = 1.0f;
        }
        mesh_distance_field field;
        field.voxel_size = voxel;
        field.band = band_voxels * voxel;
        const math::vec3 margin{field.band, field.band, field.band};
        field.origin = bounds.min - margin;
        const std::array<float, 3> spans{
            extent.x + 2.0f * field.band, extent.y + 2.0f * field.band, extent.z + 2.0f * field.band};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const auto cells = static_cast<uint32_t>(std::ceil(spans[axis] / voxel - 1e-4f));
            field.bricks[axis] = std::max(1u, (cells + distance_field_brick_cells - 1) / distance_field_brick_cells);
        }

        // A brick whose centre lies further from the surface than its own
        // half diagonal plus the band holds only distances past the band.
        const float half_diagonal = 0.5f * std::sqrt(3.0f) * static_cast<float>(distance_field_brick_cells) * voxel;
        const auto position = [&](uint32_t x, uint32_t y, uint32_t z) {
            return field.origin +
                   math::vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} * voxel;
        };
        field.brick_table.resize(static_cast<std::size_t>(field.bricks[0]) * field.bricks[1] * field.bricks[2]);
        std::size_t entry = 0;
        for (uint32_t bz = 0; bz < field.bricks[2]; ++bz)
        {
            for (uint32_t by = 0; by < field.bricks[1]; ++by)
            {
                for (uint32_t bx = 0; bx < field.bricks[0]; ++bx, ++entry)
                {
                    const uint32_t x0 = bx * distance_field_brick_cells;
                    const uint32_t y0 = by * distance_field_brick_cells;
                    const uint32_t z0 = bz * distance_field_brick_cells;
                    const float half = 0.5f * static_cast<float>(distance_field_brick_cells);
                    const math::vec3 centre = field.origin + math::vec3{static_cast<float>(x0) + half,
                                                                        static_cast<float>(y0) + half,
                                                                        static_cast<float>(z0) + half} *
                                                                 voxel;
                    const float reach = half_diagonal + field.band;
                    if (!nearest_bvh(tree, triangles, centre, reach).has_value())
                    {
                        const float value = inside(tree, triangles, centre) ? -field.band : field.band;
                        field.brick_table[entry] = distance_field_uniform_brick | quantize_distance(value, field.band);
                        continue;
                    }
                    field.brick_table[entry] = field.kept_bricks();
                    const std::size_t first = field.samples.size();
                    field.samples.resize(first + distance_field_brick_size);
                    std::size_t at = first;
                    for (uint32_t z = 0; z < distance_field_brick_samples; ++z)
                    {
                        for (uint32_t y = 0; y < distance_field_brick_samples; ++y)
                        {
                            for (uint32_t x = 0; x < distance_field_brick_samples; ++x, ++at)
                            {
                                const math::vec3 point = position(x0 + x, y0 + y, z0 + z);
                                const std::optional<bvh_nearest> nearest =
                                    nearest_bvh(tree, triangles, point, field.band);
                                float distance = nearest.has_value() ? nearest->distance : field.band;
                                if (inside(tree, triangles, point))
                                {
                                    distance = -distance;
                                }
                                field.samples[at] = quantize_distance(distance, field.band);
                            }
                        }
                    }
                }
            }
        }
        return field;
    }

    std::vector<bvh_triangle> full_level_triangles(const mesh_data& mesh)
    {
        std::vector<bvh_triangle> triangles;
        if (mesh.vertex_stride < sizeof(math::vec3) || mesh.vertex_bytes.size() < mesh.vertex_stride)
        {
            return triangles;
        }
        const auto vertex_count = static_cast<uint32_t>(mesh.vertex_bytes.size() / mesh.vertex_stride);
        const auto add = [&](uint32_t a, uint32_t b, uint32_t c)
        {
            if (a < vertex_count && b < vertex_count && c < vertex_count)
            {
                triangles.push_back(bvh_triangle{position_of(mesh, a), position_of(mesh, b), position_of(mesh, c)});
            }
        };
        if (mesh.indices.empty())
        {
            for (uint32_t v = 0; v + 2 < vertex_count; v += 3)
            {
                add(v, v + 1, v + 2);
            }
        }
        else
        {
            const std::size_t full = full_level_index_count(mesh);
            triangles.reserve(full / 3);
            for (std::size_t i = 0; i + 2 < full; i += 3)
            {
                add(mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]);
            }
        }
        return triangles;
    }

    std::optional<mesh_distance_field> build_mesh_distance_field(const mesh_data& mesh,
                                                                 const distance_field_options& options)
    {
        const std::vector<bvh_triangle> triangles = full_level_triangles(mesh);
        if (triangles.empty())
        {
            return std::nullopt;
        }
        core::math::aabb bounds{triangles.front().a, triangles.front().a};
        for (const bvh_triangle& t : triangles)
        {
            bounds = core::math::merge(core::math::merge(core::math::merge(bounds, t.a), t.b), t.c);
        }
        return build_distance_field(triangles, bounds, options);
    }
} // namespace assets
