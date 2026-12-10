// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/light_component.hpp>

#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/ies_profile.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // The profiles loaded from files, by path, while held.
    struct ies_profile_cache
    {
        std::mutex mutex;
        std::unordered_map<std::string, std::weak_ptr<const assets::ies_table>> loaded;
    };

    ies_profile_cache& loaded_ies_profiles()
    {
        static ies_profile_cache cache;
        return cache;
    }
} // namespace

std::shared_ptr<const assets::ies_table> runtime::load_ies_profile(const std::string& path,
                                                                   const engine_services* services)
{
    ies_profile_cache& cache = loaded_ies_profiles();
    {
        const std::lock_guard lock{cache.mutex};
        std::erase_if(cache.loaded, [](const auto& entry) { return entry.second.expired(); });
        if (const auto found = cache.loaded.find(path); found != cache.loaded.end())
        {
            if (std::shared_ptr<const assets::ies_table> held = found->second.lock())
            {
                return held;
            }
        }
    }
    std::optional<assets::ies_table> table;
    std::string error;
    // In cooked content the source is gone and its baked table stands in.
    std::optional<std::string> cooked;
    if (services != nullptr && services->asset_database != nullptr)
    {
        cooked = services->asset_database->cooked_path_of(path);
    }
    if (cooked.has_value())
    {
        std::vector<std::byte> bytes;
        if (!core::default_vfs().read_file(core::os::utf8_path(*cooked), bytes, &error))
        {
            LOG_ERR("runtime::load_ies_profile: could not read '%s': %s", cooked->c_str(), error.c_str());
            return nullptr;
        }
        table = assets::read_cooked_ies_table(bytes, &error);
    }
    else
    {
        std::string text;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
        {
            LOG_ERR("runtime::load_ies_profile: could not read '%s': %s", path.c_str(), error.c_str());
            return nullptr;
        }
        if (const std::optional<assets::ies_profile> profile = assets::parse_ies_profile(text, path, &error))
        {
            table = assets::bake_ies_table(*profile);
        }
    }
    if (!table.has_value())
    {
        LOG_ERR("runtime::load_ies_profile: '%s' is not an IES profile: %s", path.c_str(), error.c_str());
        return nullptr;
    }
    auto shared = std::make_shared<const assets::ies_table>(std::move(*table));
    const std::lock_guard lock{cache.mutex};
    cache.loaded[path] = shared;
    return shared;
}

runtime::light_component::light_component(std::unique_ptr<rendering_engine::light> light) : m_light{std::move(light)} {}

void runtime::light_component::on_attach(node& owner)
{
    if (!m_light)
    {
        return;
    }
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::light_component::on_attach: node has no scene render_world; the light has no proxy");
        return;
    }

    rendering_engine::light_proxy proxy{};
    rendering_engine::copy_light_settings(*m_light, proxy);
    proxy.ies_profile = m_ies_profile;
    proxy.light_function = m_light_function;
    proxy.light_function_size = m_light_function_size;
    // Where a node whose scale collapses its forward axis leaves the
    // direction: a spot light shines along +X, anything else straight down.
    proxy.direction = m_light->type() == rendering_engine::light_type::spot ? core::math::vec3{1.0f, 0.0f, 0.0f}
                                                                            : core::math::vec3{0.0f, 0.0f, -1.0f};
    m_placed = render_pose_stamp_of(owner, *world);
    rendering_engine::place_light(render_matrix(owner, *world), proxy);

    m_world = world;
    m_proxy = world->create_light(proxy, m_light->is_enabled());
}

void runtime::light_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_light(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::light_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_light)
    {
        m_light->set_enabled(active);
    }
    // The enabled list is the packing order, so the change reaches the
    // world now rather than at the next extraction: lights toggled in one
    // frame keep the order they were toggled in.
    if (m_world != nullptr)
    {
        m_world->set_light_enabled(m_proxy, active);
    }
}

void runtime::light_component::extract(const node& owner)
{
    if (m_world == nullptr || !m_light)
    {
        return;
    }
    rendering_engine::light_proxy* proxy = m_world->light(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    rendering_engine::copy_light_settings(*m_light, *proxy);
    proxy->ies_profile = m_ies_profile;
    proxy->light_function = m_light_function;
    proxy->light_function_size = m_light_function_size;
    // An enabled flag toggled on the settings themselves (the inspector)
    // rather than through the node.
    m_world->set_light_enabled(m_proxy, m_light->is_enabled());

    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        rendering_engine::place_light(render_matrix(owner, *m_world), *proxy);
        m_placed = placed;
    }
}

bool runtime::light_component::set_ies_profile(const std::string& path, const engine_services* services)
{
    m_ies_profile = nullptr;
    m_ies_profile_path.clear();
    if (path.empty())
    {
        return true;
    }
    std::shared_ptr<const assets::ies_table> table = load_ies_profile(path, services);
    if (table == nullptr)
    {
        return false;
    }
    m_ies_profile = std::move(table);
    m_ies_profile_path = path;
    return true;
}

bool runtime::light_component::set_light_function(const std::string& path, const engine_services* services)
{
    m_light_function = nullptr;
    m_light_function_path.clear();
    if (path.empty())
    {
        return true;
    }
    if (services == nullptr || services->renderer == nullptr)
    {
        LOG_WRN("runtime::light_component: no renderer to register the light function '%s' with", path.c_str());
        return false;
    }
    rendering_engine::material_library& materials = services->renderer->materials();
    std::string error;
    const std::shared_ptr<rendering_engine::material_template> tmpl =
        register_material_graph(materials, path, services->asset_database, error);
    if (tmpl == nullptr)
    {
        LOG_ERR("runtime::light_component: the light function '%s' did not register: %s", path.c_str(), error.c_str());
        return false;
    }
    // A surface graph's template draws in the scene pass, with its per-frame
    // group; a light function's has none.
    if (tmpl->has_frame_layout())
    {
        LOG_ERR("runtime::light_component: '%s' is a surface graph, not a light function (its domain)", path.c_str());
        return false;
    }
    std::unique_ptr<rendering_engine::material> instance = materials.create_material(tmpl->name());
    if (instance == nullptr)
    {
        return false;
    }
    m_light_function = std::move(instance);
    m_light_function_path = path;
    return true;
}
