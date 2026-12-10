// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/decal_component.hpp>

#include <exception>

#include <assets/image.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

namespace
{
    std::shared_ptr<rendering_engine::texture_asset>& map_slot(rendering_engine::decal_settings& settings,
                                                               runtime::decal_component::map which)
    {
        switch (which)
        {
        case runtime::decal_component::map::normal:
            return settings.normal_map;
        case runtime::decal_component::map::surface:
            return settings.surface_map;
        case runtime::decal_component::map::albedo:
            break;
        }
        return settings.albedo_map;
    }

    const char* map_name(runtime::decal_component::map which)
    {
        switch (which)
        {
        case runtime::decal_component::map::normal:
            return "normal";
        case runtime::decal_component::map::surface:
            return "surface";
        case runtime::decal_component::map::albedo:
            break;
        }
        return "albedo";
    }
} // namespace

runtime::decal_component::decal_component(const rendering_engine::decal_settings& settings) : m_settings{settings} {}

void runtime::decal_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::decal_component::on_attach: node has no scene render_world; the decal has no proxy");
        return;
    }

    rendering_engine::decal_proxy proxy{};
    proxy.settings = m_settings;
    proxy.active = owner.is_effective_active();
    rendering_engine::place_decal(render_matrix(owner, *world), proxy);
    m_placed = render_pose_stamp_of(owner, *world);
    m_placed_size = m_settings.size;

    m_world = world;
    m_proxy = world->create_decal(proxy);
}

void runtime::decal_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_decal(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::decal_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_world == nullptr)
    {
        return;
    }
    if (rendering_engine::decal_proxy* proxy = m_world->decal(m_proxy))
    {
        proxy->active = active;
    }
}

void runtime::decal_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::decal_proxy* proxy = m_world->decal(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    proxy->settings = m_settings;
    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed || m_settings.size != m_placed_size)
    {
        rendering_engine::place_decal(render_matrix(owner, *m_world), *proxy);
        m_placed = placed;
        m_placed_size = m_settings.size;
    }
}

bool runtime::decal_component::set_map(map which, const std::string& path, rendering_engine::asset_cache* cache)
{
    if (path.empty())
    {
        set_map(which, nullptr);
        return true;
    }
    if (cache == nullptr)
    {
        LOG_WRN("runtime::decal_component: no asset cache to load the %s map '%s' with", map_name(which), path.c_str());
        return false;
    }
    const assets::color_space space = which == map::albedo ? assets::color_space::srgb : assets::color_space::linear;
    try
    {
        set_map(which, cache->load_texture(core::os::utf8_path(path), space), path);
        return true;
    }
    catch (const std::exception& error)
    {
        LOG_WRN("runtime::decal_component: the %s map '%s' could not be loaded (%s)",
                map_name(which),
                path.c_str(),
                error.what());
        return false;
    }
}

void runtime::decal_component::set_map(map which,
                                       std::shared_ptr<rendering_engine::texture_asset> texture,
                                       std::string path)
{
    map_slot(m_settings, which) = std::move(texture);
    m_paths[static_cast<size_t>(which)] = map_slot(m_settings, which) != nullptr ? std::move(path) : std::string{};
}

const std::shared_ptr<rendering_engine::texture_asset>& runtime::decal_component::map_texture(map which) const noexcept
{
    switch (which)
    {
    case map::normal:
        return m_settings.normal_map;
    case map::surface:
        return m_settings.surface_map;
    case map::albedo:
        break;
    }
    return m_settings.albedo_map;
}

core::math::mat4 runtime::decal_component::world_box(const node& owner) const
{
    rendering_engine::decal_proxy placed{};
    placed.settings.size = m_settings.size;
    rendering_engine::place_decal(owner.world_matrix(), placed);
    return placed.box;
}
