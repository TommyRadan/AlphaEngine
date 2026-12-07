// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/foliage/foliage_renderer.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include <core/math/vec4.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // A hash of the bits of @p x and @p y, in [0, 1).
        float hash_of(float x, float y) noexcept
        {
            uint32_t a = 0;
            uint32_t b = 0;
            std::memcpy(&a, &x, sizeof(a));
            std::memcpy(&b, &y, sizeof(b));
            uint32_t h = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u + (a << 6u) + (a >> 2u));
            h ^= h >> 16u;
            h *= 0x85ebca6bu;
            h ^= h >> 13u;
            h *= 0xc2b2ae35u;
            h ^= h >> 16u;
            return static_cast<float>(h >> 8u) * (1.0f / 16777216.0f);
        }

        // The instance record of @p plant, placed by @p layer_world, its
        // brightness strayed by up to @p variation.
        mesh_instance
        record_of(const assets::foliage_instance& plant, const core::math::mat4& layer_world, float variation) noexcept
        {
            const float c = std::cos(plant.yaw) * plant.scale;
            const float s = std::sin(plant.yaw) * plant.scale;
            core::math::mat4 local{};
            local.m[0] = c;
            local.m[1] = s;
            local.m[4] = -s;
            local.m[5] = c;
            local.m[10] = plant.scale;
            local.m[12] = plant.position.x;
            local.m[13] = plant.position.y;
            local.m[14] = plant.position.z;
            mesh_instance record{};
            record.model = layer_world * local;
            if (variation > 0.0f)
            {
                const float brightness = 1.0f + variation * (2.0f * hash_of(plant.position.x, plant.position.y) - 1.0f);
                record.color = core::math::vec4{brightness, brightness, brightness, 1.0f};
            }
            return record;
        }

        // The box a billboard card of @p bounds sweeps as it turns about its
        // up (+Z): its height, and its reach across X and Y every way.
        core::math::aabb swept_bounds(const core::math::aabb& bounds) noexcept
        {
            const float reach = std::max(
                {std::abs(bounds.min.x), std::abs(bounds.max.x), std::abs(bounds.min.y), std::abs(bounds.max.y)});
            return core::math::aabb{core::math::vec3{-reach, -reach, bounds.min.z},
                                    core::math::vec3{reach, reach, bounds.max.z}};
        }

        // The indices level @p lod of @p mesh draws, from its first index:
        // the whole geometry when it has no levels of its own.
        std::pair<uint32_t, uint32_t> index_range(const mesh_asset& mesh, uint32_t lod) noexcept
        {
            if (mesh.lods.empty())
            {
                return {0u, mesh.index_count};
            }
            const assets::mesh_lod& level = mesh.lods[std::min<std::size_t>(lod, mesh.lods.size() - 1)];
            return {level.first_index, level.index_count};
        }

        // How far @p world stretches a distance, by its X axis.
        float scale_of(const core::math::mat4& world) noexcept
        {
            return std::sqrt(world.m[0] * world.m[0] + world.m[1] * world.m[1] + world.m[2] * world.m[2]);
        }
    } // namespace

    void foliage_renderer::set_instances(render_world& world,
                                         std::shared_ptr<const std::vector<assets::foliage_instance>> instances,
                                         std::span<const core::math::aabb> type_bounds,
                                         float cell_size)
    {
        clear(world);
        m_instances = std::move(instances);
        if (m_instances != nullptr)
        {
            m_grid.build(*m_instances, type_bounds, cell_size);
        }
        else
        {
            m_grid.clear();
        }
        m_levels.assign(m_grid.cells().size(), foliage_culled);
        m_draws.assign(m_grid.cells().size(), cell_draw{});
        m_stats = {};
    }

    void foliage_renderer::update(render_world& world,
                                  const core::math::vec3& viewer,
                                  const core::math::mat4& layer_world,
                                  std::span<const foliage_type_draw> types,
                                  uint32_t layer_mask)
    {
        PROFILE_SCOPE("foliage_renderer::update");
        m_stats = {};
        m_stats.instances = m_instances != nullptr ? m_instances->size() : 0;
        if (m_grid.cells().empty())
        {
            return;
        }

        // A layer moved, or plants tinted otherwise, writes every record
        // again: its draws go, to be made afresh below.
        bool rewrite = !m_layer_world_known || layer_world != m_layer_world || m_tint_variation.size() != types.size();
        for (std::size_t i = 0; !rewrite && i < types.size(); ++i)
        {
            rewrite = m_tint_variation[i] != types[i].tint_variation;
        }
        if (rewrite)
        {
            clear(world);
            m_layer_world = layer_world;
            m_layer_world_known = true;
            m_tint_variation.clear();
            for (const foliage_type_draw& type : types)
            {
                m_tint_variation.push_back(type.tint_variation);
            }
        }

        std::vector<foliage_lod_distances> distances;
        distances.reserve(types.size());
        for (const foliage_type_draw& type : types)
        {
            distances.push_back(type.distances);
        }
        const core::math::vec4 local =
            core::math::inverse(layer_world) * core::math::vec4{viewer.x, viewer.y, viewer.z, 1.0f};
        m_stats.selection =
            select_foliage_cells(m_grid.cells(), distances, core::math::vec3{local.x, local.y, local.z}, m_levels);

        const std::span<const foliage_cell> cells = m_grid.cells();
        for (std::size_t i = 0; i < cells.size(); ++i)
        {
            const uint8_t level = m_levels[i];
            if (level == foliage_culled || cells[i].type >= types.size() ||
                !draw_cell(world, i, level, types[cells[i].type], layer_mask))
            {
                drop_cell(world, i);
            }
            else
            {
                ++m_stats.draws;
            }
        }
    }

    bool foliage_renderer::draw_cell(
        render_world& world, std::size_t index, uint8_t level, const foliage_type_draw& type, uint32_t layer_mask)
    {
        const foliage_level_draw& drawn = type.levels[level];
        if (drawn.mesh == nullptr || drawn.mat == nullptr || drawn.mesh->index_count == 0)
        {
            return false;
        }
        const foliage_cell& cell = m_grid.cells()[index];
        cell_draw& draw = m_draws[index];

        mesh_description description{};
        description.mesh = drawn.mesh;
        description.mat = drawn.mat;
        description.bounds = core::math::transform(cell.bounds, m_layer_world);
        description.placed = false;
        description.instanced = true;
        description.casts_shadow = type.casts_shadow && !drawn.billboard;
        description.layer_mask = layer_mask;
        description.instance_cull_distance = type.distances.cull_distance * scale_of(m_layer_world);
        if (drawn.billboard)
        {
            description.instance_bounds = swept_bounds(drawn.mesh->bounds);
        }
        description.name = "foliage";

        const auto [first_index, index_count] = index_range(*drawn.mesh, drawn.lod);
        mesh_indirect_args args{};
        args.index_count = index_count;
        args.instance_count = cell.count;
        args.first_index = first_index;

        if (!draw.proxy.valid())
        {
            std::vector<mesh_instance> records;
            records.reserve(cell.count);
            const std::span<const uint32_t> order = m_grid.order().subspan(cell.first, cell.count);
            for (const uint32_t plant : order)
            {
                records.push_back(record_of((*m_instances)[plant], m_layer_world, type.tint_variation));
            }
            draw.proxy = world.create_mesh(description, core::math::mat4{});
            world.write_mesh_instances(draw.proxy, records, 0, cell.count, args);
            world.set_mesh_visible(draw.proxy, m_visible);
            ++m_stats.draws_created;
        }
        else if (draw.level != level || draw.mesh != drawn.mesh.get() || draw.lod != drawn.lod || draw.mat != drawn.mat)
        {
            world.set_mesh_source(draw.proxy, description);
            // The records stay as they are: the draw's arguments alone
            // change, read over the proxy's own records, which copies none.
            if (const mesh_proxy* proxy = world.mesh(draw.proxy); proxy != nullptr)
            {
                world.write_mesh_instances(draw.proxy, proxy->instances.records, 0, 0, args);
            }
            ++m_stats.draws_switched;
        }
        draw.level = level;
        draw.mesh = drawn.mesh.get();
        draw.lod = drawn.lod;
        draw.mat = drawn.mat;
        return true;
    }

    void foliage_renderer::drop_cell(render_world& world, std::size_t index)
    {
        cell_draw& draw = m_draws[index];
        if (draw.proxy.valid())
        {
            world.destroy_mesh(draw.proxy);
        }
        draw = cell_draw{};
    }

    void foliage_renderer::set_visible(render_world& world, bool visible)
    {
        m_visible = visible;
        for (const cell_draw& draw : m_draws)
        {
            if (draw.proxy.valid())
            {
                world.set_mesh_visible(draw.proxy, visible);
            }
        }
    }

    void foliage_renderer::clear(render_world& world)
    {
        for (std::size_t i = 0; i < m_draws.size(); ++i)
        {
            drop_cell(world, i);
        }
        std::fill(m_levels.begin(), m_levels.end(), foliage_culled);
        m_layer_world_known = false;
    }

    mesh_proxy_handle foliage_renderer::draw_of(std::size_t cell) const noexcept
    {
        return cell < m_draws.size() ? m_draws[cell].proxy : mesh_proxy_handle{};
    }
} // namespace rendering_engine
