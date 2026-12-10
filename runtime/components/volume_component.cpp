// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/volume_component.hpp>

#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <assets/volume_grid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

namespace
{
    // The volumes loaded by path and still held somewhere, shared by
    // every component that names the same file.
    struct volume_cache
    {
        std::mutex mutex;
        std::unordered_map<std::string, std::weak_ptr<const assets::volume_asset>> loaded;
    };

    volume_cache& loaded_volumes()
    {
        static volume_cache cache;
        return cache;
    }
} // namespace

std::shared_ptr<const assets::volume_asset> runtime::load_volume(const std::string& path)
{
    volume_cache& cache = loaded_volumes();
    {
        const std::lock_guard lock{cache.mutex};
        std::erase_if(cache.loaded, [](const auto& entry) { return entry.second.expired(); });
        if (const auto found = cache.loaded.find(path); found != cache.loaded.end())
        {
            if (std::shared_ptr<const assets::volume_asset> held = found->second.lock())
            {
                return held;
            }
        }
    }
    std::vector<std::byte> bytes;
    std::string error;
    if (!core::default_vfs().read_file(core::os::utf8_path(path), bytes, &error))
    {
        LOG_ERR("runtime::load_volume: could not read '%s': %s", path.c_str(), error.c_str());
        return nullptr;
    }
    std::optional<assets::volume_asset> volume = assets::read_volume(bytes, path, error);
    if (!volume.has_value())
    {
        LOG_ERR("runtime::load_volume: %s", error.c_str());
        return nullptr;
    }
    if (volume->find("density") == nullptr)
    {
        LOG_WRN("runtime::load_volume: '%s' has no grid named 'density'; the volume draws nothing", path.c_str());
    }
    auto shared = std::make_shared<const assets::volume_asset>(std::move(*volume));
    const std::lock_guard lock{cache.mutex};
    cache.loaded[path] = shared;
    return shared;
}

void runtime::volume_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::volume_component::on_attach: node has no scene render_world; the volume has no proxy");
        return;
    }
    rendering_engine::volume_proxy proxy{};
    proxy.settings = m_settings;
    proxy.active = owner.is_effective_active();
    proxy.world = render_matrix(owner, *world);
    m_placed = render_pose_stamp_of(owner, *world);
    m_world = world;
    m_proxy = world->create_volume(proxy);
}

void runtime::volume_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_volume(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::volume_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_world == nullptr)
    {
        return;
    }
    if (rendering_engine::volume_proxy* proxy = m_world->volume(m_proxy))
    {
        proxy->active = active;
    }
}

void runtime::volume_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::volume_proxy* proxy = m_world->volume(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }
    proxy->settings = m_settings;
    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        proxy->world = render_matrix(owner, *m_world);
        m_placed = placed;
    }
}

bool runtime::volume_component::set_volume(const std::string& path)
{
    if (path.empty())
    {
        m_settings.asset = nullptr;
        m_path.clear();
        return true;
    }
    std::shared_ptr<const assets::volume_asset> volume = load_volume(path);
    if (volume == nullptr)
    {
        return false;
    }
    m_settings.asset = std::move(volume);
    m_path = path;
    return true;
}
