// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/irradiance_volume_component.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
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
    m_placed_version = owner.world_version() + 1;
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
    const uint64_t version = owner.world_version();
    if (version != m_placed_version)
    {
        proxy->world = owner.world_matrix();
        m_placed_version = version;
    }
    proxy->enabled = m_active;
    // The probes, sharing the asset's ownership.
    proxy->volume =
        m_baked != nullptr ? std::shared_ptr<const assets::irradiance_volume>(m_baked, &m_baked->volume) : nullptr;
}

void runtime::irradiance_volume_component::set_size(const core::math::vec3& size) noexcept
{
    m_size = core::math::vec3{std::max(size.x, 0.01f), std::max(size.y, 0.01f), std::max(size.z, 0.01f)};
}

void runtime::irradiance_volume_component::set_spacing(float spacing) noexcept
{
    m_spacing = std::max(spacing, 0.05f);
}

void runtime::irradiance_volume_component::set_baked(std::shared_ptr<const irradiance_volume_asset> volume) noexcept
{
    m_baked = std::move(volume);
}
