// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/mesh_component.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

#include <assets/mesh_data.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

runtime::mesh_component::mesh_component(rendering_engine::gpu::device& device,
                                        rendering_engine::material* material,
                                        const assets::mesh_data& mesh)
    : m_material{material}, m_private{true}, m_drawn{true}
{
    m_private_mesh = rendering_engine::upload_mesh(device, mesh, mesh.format);
    if (m_private_mesh == nullptr)
    {
        LOG_WRN("runtime::mesh_component: mesh has no vertices; nothing uploaded");
        return;
    }
    m_bounds = mesh.bounds.has_value() ? mesh.bounds : mesh.compute_bounds();
}

runtime::mesh_component::mesh_component(rendering_engine::material* material,
                                        std::shared_ptr<rendering_engine::mesh_asset> mesh)
    : m_material{material}, m_mesh{std::move(mesh)}, m_drawn{true}
{
}

runtime::mesh_component::mesh_component(std::shared_ptr<rendering_engine::material> material,
                                        std::shared_ptr<rendering_engine::mesh_asset> mesh)
    : m_owned_material{std::move(material)}, m_material{m_owned_material.get()}, m_mesh{std::move(mesh)},
      m_drawn{m_material != nullptr}
{
}

std::optional<core::math::aabb> runtime::mesh_component::local_bounds() const
{
    if (!m_drawn)
    {
        return std::nullopt;
    }
    if (m_private)
    {
        return m_bounds;
    }
    if (m_mesh == nullptr)
    {
        return std::nullopt;
    }
    return m_mesh->bounds;
}

void runtime::mesh_component::set_joint_matrices(std::span<const core::math::mat4> matrices)
{
    m_joints.assign(matrices.begin(), matrices.end());
    ++m_joints_revision;
}

std::size_t runtime::mesh_component::morph_target_count() const noexcept
{
    const rendering_engine::mesh_asset* drawn = m_private ? m_private_mesh.get() : m_mesh.get();
    return drawn != nullptr ? drawn->morph_target_count : 0;
}

std::size_t runtime::mesh_component::find_morph_target(std::string_view name) const noexcept
{
    const rendering_engine::mesh_asset* drawn = m_private ? m_private_mesh.get() : m_mesh.get();
    if (drawn == nullptr)
    {
        return no_morph_target;
    }
    for (std::size_t t = 0; t < drawn->morph_target_names.size(); ++t)
    {
        if (drawn->morph_target_names[t] == name)
        {
            return t;
        }
    }
    return no_morph_target;
}

float runtime::mesh_component::morph_weight(std::size_t target) const noexcept
{
    return target < m_morph_weights.size() ? m_morph_weights[target] : 0.0f;
}

void runtime::mesh_component::set_morph_weights(std::span<const float> weights)
{
    const std::size_t count = std::min(weights.size(), morph_target_count());
    if (m_morph_weights.size() == count &&
        std::equal(weights.begin(), weights.begin() + static_cast<std::ptrdiff_t>(count), m_morph_weights.begin()))
    {
        return;
    }
    m_morph_weights.assign(weights.begin(), weights.begin() + static_cast<std::ptrdiff_t>(count));
    ++m_morph_revision;
}

bool runtime::mesh_component::set_morph_weight(std::size_t target, float weight)
{
    if (target >= morph_target_count())
    {
        return false;
    }
    if (m_morph_weights.size() <= target)
    {
        m_morph_weights.resize(target + 1, 0.0f);
    }
    else if (m_morph_weights[target] == weight)
    {
        return true;
    }
    m_morph_weights[target] = weight;
    ++m_morph_revision;
    return true;
}

void runtime::mesh_component::on_attach(node& owner)
{
    if (!m_drawn)
    {
        return;
    }
    runtime::scene* scene = owner.scene();
    m_world = scene != nullptr ? scene->world() : nullptr;
    if (m_world == nullptr)
    {
        LOG_WRN("runtime::mesh_component::on_attach: node has no scene render_world; the mesh has no proxy");
        return;
    }
    create_proxy(owner);
}

void runtime::mesh_component::on_destroy()
{
    destroy_proxy();
    m_world = nullptr;
}

void runtime::mesh_component::on_active_changed(node& owner, bool active)
{
    if (active)
    {
        create_proxy(owner);
    }
    else
    {
        destroy_proxy();
    }
}

void runtime::mesh_component::extract(const node& owner)
{
    if (m_world == nullptr || !m_proxy.valid())
    {
        return;
    }

    if (m_joints_revision != m_written_joints_revision)
    {
        m_world->set_mesh_joints(m_proxy, m_joints);
        m_written_joints_revision = m_joints_revision;
    }

    if (m_morph_revision != m_written_morph_revision)
    {
        m_world->set_mesh_morph_weights(m_proxy, m_morph_weights);
        m_written_morph_revision = m_morph_revision;
    }

    const uint64_t version = owner.world_version();
    if (version != m_placed_version)
    {
        m_world->set_mesh_world(m_proxy, owner.world_matrix());
        m_placed_version = version;
    }
}

void runtime::mesh_component::create_proxy(const node& owner)
{
    if (m_world == nullptr || !m_drawn || m_proxy.valid())
    {
        return;
    }

    rendering_engine::mesh_description description{};
    description.mesh = m_private ? m_private_mesh : m_mesh;
    description.mat = m_material;
    if (description.mesh != nullptr)
    {
        description.bounds = m_private ? m_bounds : std::optional<core::math::aabb>{description.mesh->bounds};
        // A mesh with morph targets is culled by the box its targets reach;
        // local_bounds() stays the shape at rest.
        if (description.bounds.has_value())
        {
            description.bounds =
                rendering_engine::morph_cull_bounds(description.mesh->morph_reach, *description.bounds);
        }
    }
    description.name = "mesh_component";

    m_proxy = m_world->create_mesh(description, owner.world_matrix());
    m_placed_version = owner.world_version();
    // The first extraction hands a new proxy the current palette and
    // weights.
    m_written_joints_revision = 0;
    m_written_morph_revision = 0;
}

void runtime::mesh_component::destroy_proxy()
{
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->destroy_mesh(m_proxy);
    }
    m_proxy = {};
}
