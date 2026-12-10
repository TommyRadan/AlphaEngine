// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/surface_cards.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

#include <assets/bvh.hpp>
#include <assets/mesh_distance_field.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        float component(const math::vec3& v, uint32_t axis) noexcept
        {
            return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
        }

        void set_component(math::vec3& v, uint32_t axis, float value) noexcept
        {
            (axis == 0 ? v.x : (axis == 1 ? v.y : v.z)) = value;
        }

        uint32_t texels_along(float extent, const surface_card_options& options) noexcept
        {
            const float wanted = std::round(extent * options.texels_per_unit);
            const auto lowest = static_cast<float>(options.min_texels);
            const auto highest = static_cast<float>(std::max(options.max_texels, options.min_texels));
            return static_cast<uint32_t>(std::clamp(wanted, lowest, highest));
        }
    } // namespace

    std::vector<surface_card> place_surface_cards(std::span<const bvh_triangle> triangles,
                                                  const bvh& tree,
                                                  const math::aabb& bounds,
                                                  const surface_card_options& options)
    {
        std::vector<surface_card> cards;
        if (triangles.empty() || tree.nodes.empty())
        {
            return cards;
        }
        const math::vec3 extent = bounds.max - bounds.min;
        const float largest = std::max({extent.x, extent.y, extent.z});
        if (!(largest > 0.0f) || !std::isfinite(largest))
        {
            return cards;
        }
        // A face narrower than this along a side is degenerate: a flat
        // mesh's edge-on faces. The rays start this far outside the bounds,
        // so a face lying in the bounds' plane is met.
        const float degenerate = largest * 1e-4f;
        const float margin = largest * 1e-3f + 1e-4f;
        const uint32_t rays = std::max(options.coverage_rays, 1u);

        for (uint32_t face = 0; face < surface_card_faces; ++face)
        {
            const uint32_t axis = surface_card_axis(face);
            const float side = surface_card_side(face);
            const std::array<uint32_t, 2> tangents = surface_card_tangents(face);
            const float width = component(extent, tangents[0]);
            const float height = component(extent, tangents[1]);
            if (width <= degenerate || height <= degenerate)
            {
                continue;
            }

            // A grid of rays over the face, at the centres of its cells,
            // from just outside it through the bounds.
            math::vec3 direction{0.0f, 0.0f, 0.0f};
            set_component(direction, axis, -side);
            const float start =
                side > 0.0f ? component(bounds.max, axis) + margin : component(bounds.min, axis) - margin;
            const float reach = component(extent, axis) + 2.0f * margin;
            uint32_t hits = 0;
            for (uint32_t v = 0; v < rays; ++v)
            {
                for (uint32_t u = 0; u < rays; ++u)
                {
                    math::vec3 origin{0.0f, 0.0f, 0.0f};
                    set_component(origin, axis, start);
                    set_component(origin,
                                  tangents[0],
                                  component(bounds.min, tangents[0]) +
                                      width * (static_cast<float>(u) + 0.5f) / static_cast<float>(rays));
                    set_component(origin,
                                  tangents[1],
                                  component(bounds.min, tangents[1]) +
                                      height * (static_cast<float>(v) + 0.5f) / static_cast<float>(rays));
                    if (intersect_bvh(tree, triangles, origin, direction, 0.0f, reach).has_value())
                    {
                        ++hits;
                    }
                }
            }
            const float coverage = static_cast<float>(hits) / static_cast<float>(rays * rays);
            if (hits == 0 || coverage < options.min_coverage)
            {
                continue;
            }
            surface_card card{};
            card.face = face;
            card.min = bounds.min;
            card.max = bounds.max;
            card.width = texels_along(width, options);
            card.height = texels_along(height, options);
            card.coverage = coverage;
            cards.push_back(card);
        }
        return cards;
    }

    std::vector<surface_card> build_mesh_surface_cards(const mesh_data& mesh, const surface_card_options& options)
    {
        const std::vector<bvh_triangle> triangles = full_level_triangles(mesh);
        if (triangles.empty())
        {
            return {};
        }
        math::aabb bounds{triangles.front().a, triangles.front().a};
        for (const bvh_triangle& t : triangles)
        {
            bounds = math::merge(math::merge(math::merge(bounds, t.a), t.b), t.c);
        }
        const bvh tree = build_bvh(triangles);
        return place_surface_cards(triangles, tree, bounds, options);
    }
} // namespace assets
