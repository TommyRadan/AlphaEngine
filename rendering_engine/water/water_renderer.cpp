// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/water/water_renderer.hpp>

#include <cmath>
#include <optional>
#include <utility>

#include <assets/mesh_data.hpp>
#include <core/math/aabb.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/water/water_mesh.hpp>

namespace
{
    rendering_engine::mesh_description describe(const std::shared_ptr<rendering_engine::mesh_asset>& mesh,
                                                rendering_engine::material* mat,
                                                const std::optional<core::math::aabb>& bounds,
                                                const rendering_engine::water_draw_settings& settings)
    {
        rendering_engine::mesh_description description{};
        description.mesh = mesh;
        description.mat = mat;
        description.bounds = bounds;
        description.casts_shadow = false;
        description.layer_mask = settings.layer_mask;
        description.name = "water";
        return description;
    }
} // namespace

core::math::mat4 rendering_engine::water_ocean_placement(const core::math::mat4& water_world,
                                                         const core::math::vec3& viewer,
                                                         float cell_size)
{
    const float step = cell_size > 0.0f ? cell_size : 1.0f;
    const float height = water_world.data()[14];
    return core::math::translate(
        core::math::vec3{std::round(viewer.x / step) * step, std::round(viewer.y / step) * step, height});
}

void rendering_engine::water_renderer::set_material(material* mat)
{
    m_material = mat;
}

void rendering_engine::water_renderer::release(render_world& world)
{
    if (m_proxy.valid())
    {
        world.destroy_mesh(m_proxy);
    }
    m_proxy = {};
    m_mesh.reset();
}

void rendering_engine::water_renderer::set_visible(render_world& world, bool visible)
{
    m_visible = visible;
    if (m_proxy.valid())
    {
        world.set_mesh_visible(m_proxy, visible);
    }
}

void rendering_engine::water_renderer::update(render_world& world,
                                              gpu::device& device,
                                              const core::math::mat4& water_world,
                                              const core::math::vec3& viewer,
                                              const water_draw_settings& settings)
{
    PROFILE_SCOPE("water_renderer::update");
    if (m_material == nullptr)
    {
        release(world);
        return;
    }
    if (m_mesh == nullptr || !(settings == m_built))
    {
        release(world);
        m_built = settings;
        const assets::mesh_data data = settings.body == water_body::ocean
                                           ? build_water_ocean_grid(settings.size.x, settings.cell_size, settings.reach)
                                           : build_water_lake_grid(settings.size, settings.cell_size, settings.reach);
        m_mesh = upload_mesh(device, data, data.format);
        if (m_mesh == nullptr)
        {
            return;
        }
        m_described_material = m_material;
        m_placement = settings.body == water_body::ocean
                          ? water_ocean_placement(water_world, viewer, settings.cell_size)
                          : water_world;
        m_proxy = world.create_mesh(describe(m_mesh, m_material, data.bounds, settings), m_placement);
        if (!m_visible)
        {
            world.set_mesh_visible(m_proxy, false);
        }
        return;
    }
    if (m_material != m_described_material)
    {
        m_described_material = m_material;
        world.set_mesh_source(m_proxy, describe(m_mesh, m_material, m_mesh->bounds, settings));
    }
    const core::math::mat4 placement = settings.body == water_body::ocean
                                           ? water_ocean_placement(water_world, viewer, settings.cell_size)
                                           : water_world;
    if (!(placement == m_placement))
    {
        m_placement = placement;
        world.set_mesh_world(m_proxy, placement);
    }
}
