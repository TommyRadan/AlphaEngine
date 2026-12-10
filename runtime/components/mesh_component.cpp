// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/mesh_component.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/half_float_texture.hpp>
#include <assets/mesh_data.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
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

std::span<const std::string> runtime::mesh_component::morph_target_names() const noexcept
{
    const rendering_engine::mesh_asset* drawn = m_private ? m_private_mesh.get() : m_mesh.get();
    return drawn != nullptr ? std::span<const std::string>{drawn->morph_target_names} : std::span<const std::string>{};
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
    PROFILE_SCOPE("mesh: attach");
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

    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        m_world->set_mesh_world(m_proxy, render_matrix(owner, *m_world));
        m_placed = placed;
    }
}

namespace
{
    // A lightmap loaded and still held, with the write time of the file it
    // was read from.
    struct cached_lightmap
    {
        std::weak_ptr<const runtime::lightmap_asset> asset;
        std::optional<std::filesystem::file_time_type> written;
    };

    // The lightmaps loaded and still held, by the path they were loaded
    // from, so meshes drawn with one lightmap share one copy of it.
    struct lightmap_cache
    {
        std::mutex mutex;
        std::unordered_map<std::string, cached_lightmap> loaded;
    };

    lightmap_cache& loaded_lightmaps()
    {
        static lightmap_cache cache;
        return cache;
    }
} // namespace

std::shared_ptr<const runtime::lightmap_asset> runtime::load_lightmap(const std::string& path,
                                                                      const engine_services* services)
{
    // In cooked content the source is gone and the cooked file stands in.
    std::string file = path;
    if (services != nullptr && services->asset_database != nullptr)
    {
        if (std::optional<std::string> cooked = services->asset_database->cooked_path_of(path))
        {
            file = *cooked;
        }
    }
    const std::filesystem::path location = core::os::utf8_path(file);
    const std::optional<std::filesystem::file_time_type> written = core::default_vfs().last_write_time(location);
    lightmap_cache& cache = loaded_lightmaps();
    {
        const std::lock_guard lock{cache.mutex};
        // Lightmaps no longer held go, so the cache holds no more than is
        // loaded.
        std::erase_if(cache.loaded, [](const auto& entry) { return entry.second.asset.expired(); });
        // A file written since it was read (a bake wrote it again) is read
        // afresh; otherwise the copy loaded is shared.
        if (const auto found = cache.loaded.find(path); found != cache.loaded.end() && found->second.written == written)
        {
            if (std::shared_ptr<const lightmap_asset> held = found->second.asset.lock())
            {
                return held;
            }
        }
    }
    std::vector<std::byte> bytes;
    std::string error;
    if (!core::default_vfs().read_file(location, bytes, &error))
    {
        LOG_ERR("runtime::load_lightmap: could not read '%s': %s", path.c_str(), error.c_str());
        return nullptr;
    }
    std::optional<assets::lightmap> lightmap = assets::decode_half_float_texture(bytes, error);
    if (!lightmap.has_value())
    {
        LOG_ERR("runtime::load_lightmap: '%s' is not a lightmap: %s", path.c_str(), error.c_str());
        return nullptr;
    }
    auto asset = std::make_shared<lightmap_asset>();
    asset->path = path;
    asset->lightmap = std::move(*lightmap);
    const std::lock_guard lock{cache.mutex};
    cache.loaded[path] = cached_lightmap{asset, written};
    return asset;
}

rendering_engine::mesh_description runtime::mesh_component::describe() const
{
    rendering_engine::mesh_description description{};
    description.mesh = m_deformed ? m_deformed_mesh : m_private ? m_private_mesh : m_mesh;
    description.mat = m_material;
    if (description.mesh != nullptr)
    {
        description.bounds = m_deformed  ? m_deformed_bounds
                             : m_private ? m_bounds
                                         : std::optional<core::math::aabb>{description.mesh->bounds};
        // A mesh with morph targets is culled by the box its targets reach;
        // local_bounds() stays the shape at rest.
        if (description.bounds.has_value())
        {
            description.bounds =
                rendering_engine::morph_cull_bounds(description.mesh->morph_reach, *description.bounds);
        }
    }
    if (m_lightmap != nullptr)
    {
        // The levels, sharing the asset's ownership.
        description.lightmap = std::shared_ptr<const assets::lightmap>(m_lightmap, &m_lightmap->lightmap);
        description.lightmap_scale_offset = m_lightmap_scale_offset;
    }
    description.name = "mesh_component";
    return description;
}

void runtime::mesh_component::create_proxy(const node& owner)
{
    if (m_world == nullptr || !m_drawn || m_proxy.valid())
    {
        return;
    }

    m_proxy = m_world->create_mesh(describe(), render_matrix(owner, *m_world));
    m_placed = render_pose_stamp_of(owner, *m_world);
    // The first extraction hands a new proxy the current palette and
    // weights.
    m_written_joints_revision = 0;
    m_written_morph_revision = 0;
}

void runtime::mesh_component::set_deformed_mesh(rendering_engine::gpu::device& device, const assets::mesh_data& mesh)
{
    m_deformed_mesh = rendering_engine::upload_mesh(device, mesh, mesh.format);
    m_deformed_bounds = mesh.bounds.has_value() ? mesh.bounds : mesh.compute_bounds();
    m_deformed = true;
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->set_mesh_source(m_proxy, describe());
    }
}

void runtime::mesh_component::clear_deformed_mesh()
{
    if (!m_deformed)
    {
        return;
    }
    m_deformed = false;
    m_deformed_mesh = nullptr;
    m_deformed_bounds.reset();
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->set_mesh_source(m_proxy, describe());
    }
}

void runtime::mesh_component::set_lightmap(std::shared_ptr<const lightmap_asset> lightmap)
{
    m_lightmap = std::move(lightmap);
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->set_mesh_source(m_proxy, describe());
    }
}

void runtime::mesh_component::set_lightmap_scale_offset(const core::math::vec4& scale_offset)
{
    m_lightmap_scale_offset = scale_offset;
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->set_mesh_source(m_proxy, describe());
    }
}

void runtime::mesh_component::destroy_proxy()
{
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->destroy_mesh(m_proxy);
    }
    m_proxy = {};
}
