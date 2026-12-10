// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/irradiance_volume_component.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

std::shared_ptr<const runtime::irradiance_volume_asset> runtime::load_irradiance_volume(const std::string& path,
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
    std::vector<std::byte> bytes;
    std::string error;
    if (!core::default_vfs().read_file(core::os::utf8_path(file), bytes, &error))
    {
        LOG_ERR("runtime::load_irradiance_volume: could not read '%s': %s", path.c_str(), error.c_str());
        return nullptr;
    }
    std::optional<assets::irradiance_volume> volume = assets::decode_irradiance_volume(bytes, error);
    if (!volume.has_value())
    {
        LOG_ERR("runtime::load_irradiance_volume: '%s' is not an irradiance volume: %s", path.c_str(), error.c_str());
        return nullptr;
    }
    auto asset = std::make_shared<irradiance_volume_asset>();
    asset->path = path;
    asset->volume = std::move(*volume);
    return asset;
}

void runtime::irradiance_volume_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::irradiance_volume_component::on_attach: node has no scene render_world; the volume has no "
                "proxy");
        return;
    }
    m_world = world;
    m_proxy = world->create_irradiance_volume(rendering_engine::irradiance_volume_proxy{});
    m_placed = render_pose_stamp{owner.world_version() + 1, world->origin_revision()};
    extract(owner);
}

void runtime::irradiance_volume_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_irradiance_volume(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::irradiance_volume_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    m_active = active;
    if (m_world != nullptr)
    {
        if (rendering_engine::irradiance_volume_proxy* proxy = m_world->irradiance_volume(m_proxy))
        {
            proxy->enabled = active;
        }
    }
}

void runtime::irradiance_volume_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::irradiance_volume_proxy* proxy = m_world->irradiance_volume(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }
    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        proxy->world = render_matrix(owner, *m_world);
        m_placed = placed;
    }
    proxy->enabled = m_active;
    // The probes, sharing the asset's ownership.
    proxy->volume =
        m_baked != nullptr ? std::shared_ptr<const assets::irradiance_volume>(m_baked, &m_baked->volume) : nullptr;
    if (m_dynamic && m_dynamic_probes == nullptr)
    {
        // Blank probes of the box's grid, every irradiance and distance 0,
        // which the renderer fills on the GPU.
        const std::array<uint32_t, 3> counts = probe_counts();
        const std::size_t texels = static_cast<std::size_t>(counts[0]) * counts[1] * counts[2] *
                                   assets::irradiance_probe_texels * assets::irradiance_probe_texels;
        const std::vector<core::math::vec3> irradiance(texels, core::math::vec3{0.0f, 0.0f, 0.0f});
        const std::vector<core::math::vec2> moments(texels, core::math::vec2{0.0f, 0.0f});
        m_dynamic_probes = std::make_shared<const assets::irradiance_volume>(
            assets::make_irradiance_volume(counts, m_size, irradiance, moments));
    }
    proxy->dynamic = m_dynamic ? m_dynamic_probes : nullptr;
}

void runtime::irradiance_volume_component::set_dynamic(bool dynamic) noexcept
{
    m_dynamic = dynamic;
}

void runtime::irradiance_volume_component::set_size(const core::math::vec3& size) noexcept
{
    m_size = core::math::vec3{std::max(size.x, 0.01f), std::max(size.y, 0.01f), std::max(size.z, 0.01f)};
    m_dynamic_probes = nullptr;
}

void runtime::irradiance_volume_component::set_spacing(float spacing) noexcept
{
    m_spacing = std::max(spacing, 0.05f);
    m_dynamic_probes = nullptr;
}

void runtime::irradiance_volume_component::set_baked(std::shared_ptr<const irradiance_volume_asset> volume) noexcept
{
    m_baked = std::move(volume);
}
