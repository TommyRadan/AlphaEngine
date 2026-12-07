// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/terrain/terrain_renderer.hpp>

#include <utility>

#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    rendering_engine::mesh_description describe(const std::shared_ptr<rendering_engine::mesh_asset>& mesh,
                                                rendering_engine::material* mat,
                                                const std::optional<core::math::aabb>& bounds,
                                                const rendering_engine::terrain_draw_settings& settings)
    {
        rendering_engine::mesh_description description{};
        description.mesh = mesh;
        description.mat = mat;
        description.bounds = bounds;
        description.casts_shadow = settings.casts_shadow;
        description.layer_mask = settings.layer_mask;
        description.name = "terrain";
        return description;
    }
} // namespace

void rendering_engine::terrain_renderer::set_heightfield(const assets::terrain_heightfield& field)
{
    m_field = field;
    m_tree = field.valid() ? terrain_quadtree{field} : terrain_quadtree{};
    m_split.clear();
    m_rebuild = true;
}

void rendering_engine::terrain_renderer::invalidate(const assets::terrain_rect& samples)
{
    if (m_tree.empty() || samples.empty())
    {
        return;
    }
    m_tree.refresh(m_field, samples);
    for (auto& [packed, tile] : m_tiles)
    {
        tile.stale = tile.stale || m_tree.covers(tile.key, samples, m_field.heights->resolution);
    }
}

void rendering_engine::terrain_renderer::set_material(material* mat)
{
    m_material = mat;
}

std::vector<rendering_engine::terrain_tile_key> rendering_engine::terrain_renderer::tiles() const
{
    std::vector<terrain_tile_key> keys;
    keys.reserve(m_tiles.size());
    for (const auto& [packed, tile] : m_tiles)
    {
        keys.push_back(tile.key);
    }
    return keys;
}

void rendering_engine::terrain_renderer::drop_tiles(render_world& world, bool keep_split)
{
    for (const auto& [packed, tile] : m_tiles)
    {
        world.destroy_mesh(tile.proxy);
    }
    m_tiles.clear();
    if (!keep_split)
    {
        m_split.clear();
    }
}

void rendering_engine::terrain_renderer::release(render_world& world)
{
    drop_tiles(world, false);
}

void rendering_engine::terrain_renderer::set_visible(render_world& world, bool visible)
{
    m_visible = visible;
    for (const auto& [packed, tile] : m_tiles)
    {
        world.set_mesh_visible(tile.proxy, visible);
    }
}

void rendering_engine::terrain_renderer::update(render_world& world,
                                                gpu::device& device,
                                                const core::math::mat4& terrain_world,
                                                const core::math::vec3& viewer,
                                                const terrain_draw_settings& settings)
{
    PROFILE_SCOPE("terrain_renderer::update");
    if (m_tree.empty() || m_material == nullptr)
    {
        drop_tiles(world, false);
        return;
    }
    if (m_rebuild)
    {
        drop_tiles(world, true);
        m_rebuild = false;
    }

    // The viewer in the terrain's space, which the tree is built in.
    const core::math::vec4 local =
        core::math::inverse(terrain_world) * core::math::vec4{viewer.x, viewer.y, viewer.z, 1.0f};
    terrain_selection selection =
        select_terrain_tiles(m_tree, core::math::vec3{local.x, local.y, local.z}, settings.lod_distance, m_split);
    m_split = std::move(selection.split);

    const bool placed = terrain_world == m_placed_world;
    const bool described = settings == m_described && m_material == m_described_material;
    std::unordered_map<uint64_t, drawn_tile> kept;
    kept.reserve(selection.tiles.size());
    for (const terrain_tile_key& key : selection.tiles)
    {
        const uint64_t packed = key.packed();
        if (auto found = m_tiles.find(packed); found != m_tiles.end())
        {
            drawn_tile tile = std::move(found->second);
            m_tiles.erase(found);
            if (tile.stale)
            {
                tile.stale = false;
                assets::mesh_data data = assets::build_terrain_tile(m_field, m_tree.tile(key));
                if (std::shared_ptr<mesh_asset> mesh = upload_mesh(device, data, data.format); mesh != nullptr)
                {
                    tile.mesh = std::move(mesh);
                    world.set_mesh_source(tile.proxy, describe(tile.mesh, m_material, data.bounds, settings));
                }
            }
            else if (!described)
            {
                world.set_mesh_source(tile.proxy, describe(tile.mesh, m_material, tile.mesh->bounds, settings));
            }
            if (!placed)
            {
                world.set_mesh_world(tile.proxy, terrain_world);
            }
            kept.emplace(packed, std::move(tile));
            continue;
        }
        assets::mesh_data data = assets::build_terrain_tile(m_field, m_tree.tile(key));
        std::shared_ptr<mesh_asset> mesh = upload_mesh(device, data, data.format);
        if (mesh == nullptr)
        {
            continue;
        }
        drawn_tile tile{key, std::move(mesh), {}};
        tile.proxy = world.create_mesh(describe(tile.mesh, m_material, data.bounds, settings), terrain_world);
        if (!m_visible)
        {
            world.set_mesh_visible(tile.proxy, false);
        }
        kept.emplace(packed, std::move(tile));
    }
    // What is left was not selected this time.
    for (const auto& [packed, tile] : m_tiles)
    {
        world.destroy_mesh(tile.proxy);
    }
    m_tiles = std::move(kept);
    m_placed_world = terrain_world;
    m_described = settings;
    m_described_material = m_material;
}
