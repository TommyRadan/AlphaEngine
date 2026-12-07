// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/water/water_mesh.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <assets/vertex.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace
{
    namespace math = core::math;

    // A grid of xs.size() by ys.size() vertices at those coordinates, each
    // with the spacing around it (the larger of its two axes'), two
    // triangles a cell, counter-clockwise from above.
    assets::mesh_data build_grid(const std::vector<float>& xs,
                                 const std::vector<float>& x_spacing,
                                 const std::vector<float>& ys,
                                 const std::vector<float>& y_spacing,
                                 const math::vec2& reach)
    {
        const auto columns = static_cast<uint32_t>(xs.size());
        const auto rows = static_cast<uint32_t>(ys.size());
        std::vector<assets::vertex_position_uv_normal> vertices;
        vertices.reserve(static_cast<std::size_t>(columns) * rows);
        for (uint32_t j = 0; j < rows; ++j)
        {
            for (uint32_t i = 0; i < columns; ++i)
            {
                assets::vertex_position_uv_normal vertex{};
                vertex.pos = math::vec3{xs[i], ys[j], 0.0f};
                vertex.uv = math::vec2{std::max(x_spacing[i], y_spacing[j]), 0.0f};
                vertex.normal = math::vec3{0.0f, 0.0f, 1.0f};
                vertices.push_back(vertex);
            }
        }
        std::vector<uint32_t> indices;
        indices.reserve(static_cast<std::size_t>(columns - 1u) * (rows - 1u) * 6u);
        for (uint32_t j = 0; j + 1u < rows; ++j)
        {
            for (uint32_t i = 0; i + 1u < columns; ++i)
            {
                const uint32_t a = j * columns + i; // -X, -Y
                const uint32_t b = a + 1u;          // +X, -Y
                const uint32_t c = a + columns;     // -X, +Y
                const uint32_t d = c + 1u;          // +X, +Y
                indices.insert(indices.end(), {a, b, c, b, d, c});
            }
        }
        assets::mesh_data mesh = assets::mesh_data::from_vertices(vertices, std::move(indices));
        const math::vec3 grow{reach.x, reach.x, reach.y};
        mesh.bounds =
            math::aabb{math::vec3{xs.front(), ys.front(), 0.0f} - grow, math::vec3{xs.back(), ys.back(), 0.0f} + grow};
        return mesh;
    }

    // An even split of [-extent / 2, extent / 2] into cells, and each
    // vertex's spacing.
    void even_axis(float extent, uint32_t cells, std::vector<float>& coordinates, std::vector<float>& spacing)
    {
        const float step = extent / static_cast<float>(cells);
        for (uint32_t i = 0; i <= cells; ++i)
        {
            coordinates.push_back(-0.5f * extent + step * static_cast<float>(i));
            spacing.push_back(step);
        }
    }
} // namespace

assets::mesh_data
rendering_engine::build_water_lake_grid(const core::math::vec2& size, float cell_size, const core::math::vec2& reach)
{
    if (!(size.x > 0.0f) || !(size.y > 0.0f) || !(cell_size > 0.0f))
    {
        return {};
    }
    const auto cells = [cell_size](float extent)
    {
        const float wanted = std::ceil(extent / cell_size);
        return static_cast<uint32_t>(std::clamp(wanted, 1.0f, static_cast<float>(water_lake_max_cells)));
    };
    std::vector<float> xs;
    std::vector<float> x_spacing;
    std::vector<float> ys;
    std::vector<float> y_spacing;
    even_axis(size.x, cells(size.x), xs, x_spacing);
    even_axis(size.y, cells(size.y), ys, y_spacing);
    return build_grid(xs, x_spacing, ys, y_spacing, reach);
}

assets::mesh_data rendering_engine::build_water_ocean_grid(float side, float cell_size, const core::math::vec2& reach)
{
    if (!(side > 0.0f) || !(cell_size > 0.0f))
    {
        return {};
    }
    // The distance of the j-th vertex from the centre, out of n:
    // c j + g (j / n)^3, the cell size c at the centre and the growth g
    // making up the rest of the half side.
    const auto n = static_cast<float>(water_ocean_half_cells);
    const float half = 0.5f * side;
    const float growth = std::max(half - cell_size * n, 0.0f);
    const float even = growth > 0.0f ? cell_size : half / n;
    std::vector<float> coordinates;
    std::vector<float> spacing;
    const uint32_t count = 2u * water_ocean_half_cells + 1u;
    coordinates.reserve(count);
    spacing.reserve(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const float j = static_cast<float>(i) - n;
        const float t = std::fabs(j) / n;
        const float distance = even * std::fabs(j) + growth * t * t * t;
        coordinates.push_back(j < 0.0f ? -distance : distance);
        spacing.push_back(even + 3.0f * growth * t * t / n);
    }
    return build_grid(coordinates, spacing, coordinates, spacing, reach);
}
