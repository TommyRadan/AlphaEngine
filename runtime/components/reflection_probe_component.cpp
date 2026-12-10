// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/reflection_probe_component.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

std::shared_ptr<const runtime::reflection_capture_asset>
runtime::load_reflection_capture(const std::string& path, const engine_services* services)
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
        LOG_ERR("runtime::load_reflection_capture: could not read '%s': %s", path.c_str(), error.c_str());
        return nullptr;
    }
    std::optional<assets::reflection_capture> capture = assets::decode_reflection_capture(bytes, error);
    if (!capture.has_value())
    {
        LOG_ERR("runtime::load_reflection_capture: '%s' is not a reflection probe capture: %s",
                path.c_str(),
                error.c_str());
        return nullptr;
    }
    auto asset = std::make_shared<reflection_capture_asset>();
    asset->path = path;
    asset->capture = std::move(*capture);
    return asset;
}

void runtime::reflection_probe_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::reflection_probe_component::on_attach: node has no scene render_world; the probe has no "
                "proxy");
        return;
    }
    m_world = world;
    m_proxy = world->create_reflection_probe(rendering_engine::reflection_probe_proxy{});
    m_placed = render_pose_stamp{owner.world_version() + 1, world->origin_revision()};
    extract(owner);
}

void runtime::reflection_probe_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_reflection_probe(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::reflection_probe_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    m_active = active;
    if (m_world != nullptr)
    {
        if (rendering_engine::reflection_probe_proxy* proxy = m_world->reflection_probe(m_proxy))
        {
            proxy->enabled = active;
        }
    }
}

void runtime::reflection_probe_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::reflection_probe_proxy* proxy = m_world->reflection_probe(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    // A move is a new capture point and a new box; a move of the render
    // origin alone places the same probe again, captured as it was.
    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        proxy->world = render_matrix(owner, *m_world);
        if (placed.world_version != m_placed.world_version)
        {
            ++m_revision;
        }
        m_placed = placed;
    }
    proxy->half_extents = m_size * 0.5f;
    proxy->blend_distance = m_blend_distance;
    proxy->intensity = m_intensity;
    proxy->priority = m_priority;
    proxy->enabled = m_active;
    proxy->revision = m_revision;
    // The levels, sharing the asset's ownership.
    proxy->capture =
        m_baked != nullptr ? std::shared_ptr<const assets::reflection_capture>(m_baked, &m_baked->capture) : nullptr;
}

void runtime::reflection_probe_component::set_size(const core::math::vec3& size) noexcept
{
    const core::math::vec3 clamped{std::max(size.x, 0.01f), std::max(size.y, 0.01f), std::max(size.z, 0.01f)};
    if (clamped.x != m_size.x || clamped.y != m_size.y || clamped.z != m_size.z)
    {
        m_size = clamped;
        ++m_revision;
    }
}

void runtime::reflection_probe_component::set_blend_distance(float distance) noexcept
{
    m_blend_distance = std::max(distance, 0.0f);
}

void runtime::reflection_probe_component::set_intensity(float intensity) noexcept
{
    m_intensity = std::max(intensity, 0.0f);
}

void runtime::reflection_probe_component::set_priority(int priority) noexcept
{
    m_priority = priority;
}

void runtime::reflection_probe_component::capture() noexcept
{
    ++m_revision;
}

void runtime::reflection_probe_component::set_baked_capture(
    std::shared_ptr<const reflection_capture_asset> capture) noexcept
{
    m_baked = std::move(capture);
}

bool runtime::reflection_probe_component::save_capture(const node& owner,
                                                       const std::string& path,
                                                       std::string& error) const
{
    const engine_services* services = services_of(owner);
    if (services == nullptr || services->renderer == nullptr || !m_proxy.valid())
    {
        error = "the probe is in no engine's scene";
        return false;
    }
    const std::optional<assets::reflection_capture> capture =
        services->renderer->read_reflection_probe_capture(m_proxy);
    if (!capture.has_value())
    {
        error = "the probe is not captured yet";
        return false;
    }
    const std::vector<std::byte> bytes = assets::encode_reflection_capture(*capture);
    if (bytes.empty())
    {
        error = "the capture could not be encoded";
        return false;
    }
    return core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &error);
}
