// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/particle_component.hpp>

#include <algorithm>
#include <exception>
#include <unordered_map>

#include <assets/image.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // The effects loaded from files, by canonical key, while held.
    std::unordered_map<std::string, std::weak_ptr<const assets::particle_effect>>& loaded_effects()
    {
        static std::unordered_map<std::string, std::weak_ptr<const assets::particle_effect>> loaded;
        return loaded;
    }
} // namespace

std::shared_ptr<const assets::particle_effect> runtime::load_particle_effect(const std::filesystem::path& path)
{
    const core::vfs& files = core::default_vfs();
    std::string key = files.canonical_key(path);
    auto& loaded = loaded_effects();
    if (const auto it = loaded.find(key); it != loaded.end())
    {
        if (std::shared_ptr<const assets::particle_effect> held = it->second.lock())
        {
            return held;
        }
    }
    const std::string label = path.generic_string();
    std::string text;
    std::string error;
    if (!files.read_text_file(path, text, &error))
    {
        LOG_WRN("Particles: cannot read the particle effect %s: %s", label.c_str(), error.c_str());
        return nullptr;
    }
    std::optional<assets::particle_effect> effect = assets::parse_particle_effect(text, label, &error);
    if (!effect.has_value())
    {
        LOG_WRN("Particles: %s is not a particle effect: %s", label.c_str(), error.c_str());
        return nullptr;
    }
    // Drop the entries whose effects have all gone, so the map holds no
    // more than the files loaded at once.
    std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
    auto made = std::make_shared<const assets::particle_effect>(std::move(*effect));
    loaded[std::move(key)] = made;
    return made;
}

runtime::particle_component::particle_component(std::shared_ptr<const assets::particle_effect> effect)
{
    set_effect(std::move(effect));
}

void runtime::particle_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::particle_component::on_attach: node has no scene render_world; the effect has no proxy");
        return;
    }

    rendering_engine::particle_proxy proxy{};
    proxy.active = owner.is_effective_active();
    proxy.world = render_matrix(owner, *world);
    proxy.previous_world = proxy.world;
    m_world = world;
    m_proxy = world->create_particle_effect(proxy);
    m_has_previous_world = false;
    if (m_auto_play && m_effect != nullptr)
    {
        play();
    }
}

void runtime::particle_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_particle_effect(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::particle_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_world == nullptr)
    {
        return;
    }
    if (rendering_engine::particle_proxy* proxy = m_world->particle_effect(m_proxy))
    {
        proxy->active = active;
    }
}

void runtime::particle_component::advance(double seconds)
{
    if (m_effect == nullptr || seconds <= 0.0)
    {
        return;
    }
    m_pending_seconds += seconds;
    for (size_t i = 0; i < m_spawners.size(); ++i)
    {
        const assets::particle_emitter& emitter = m_effect->emitters[i];
        const rendering_engine::particle_emitter_controls controls =
            rendering_engine::resolve_particle_controls(emitter, m_parameters);
        const uint32_t spawned = m_spawners[i].advance(emitter, seconds, controls);
        m_spawns[i] = std::min(m_spawns[i] + spawned, emitter.max_particles);
    }
}

void runtime::particle_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::particle_proxy* proxy = m_world->particle_effect(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    // Both frames' poses relative to this frame's render origin, so a move
    // of the origin between them spawns nothing along the move.
    const core::math::dmat4 world = owner.world_matrix();
    proxy->effect = m_effect;
    proxy->textures = m_textures;
    proxy->meshes = m_meshes;
    proxy->previous_world = to_render_space(m_has_previous_world ? m_previous_world : world, *m_world);
    proxy->world = to_render_space(world, *m_world);
    proxy->delta_seconds = static_cast<float>(m_pending_seconds);
    proxy->max_particles = m_max_particles;
    proxy->seed = m_seed;
    proxy->clear_revision = m_clear_revision;
    proxy->emitters.resize(m_spawners.size());
    for (size_t i = 0; i < m_spawners.size(); ++i)
    {
        proxy->emitters[i].spawn_count = m_spawns[i];
        proxy->emitters[i].controls = rendering_engine::resolve_particle_controls(m_effect->emitters[i], m_parameters);
        m_spawns[i] = 0;
    }
    m_pending_seconds = 0.0;
    m_previous_world = world;
    m_has_previous_world = true;
}

bool runtime::particle_component::set_effect(const std::string& path, rendering_engine::asset_cache* cache)
{
    if (path.empty())
    {
        set_effect(nullptr);
        return true;
    }
    std::shared_ptr<const assets::particle_effect> effect = load_particle_effect(core::os::utf8_path(path));
    if (effect == nullptr)
    {
        return false;
    }
    set_effect(std::move(effect), path, cache);
    return true;
}

void runtime::particle_component::set_effect(std::shared_ptr<const assets::particle_effect> effect,
                                             std::string path,
                                             rendering_engine::asset_cache* cache)
{
    m_effect = std::move(effect);
    m_effect_path = m_effect != nullptr ? std::move(path) : std::string{};
    adopt_effect(cache);
    if (m_world != nullptr && m_auto_play && m_effect != nullptr)
    {
        play();
    }
}

void runtime::particle_component::adopt_effect(rendering_engine::asset_cache* cache)
{
    const size_t emitters = m_effect != nullptr ? m_effect->emitters.size() : 0;
    m_spawners.assign(emitters, rendering_engine::particle_spawner{});
    m_spawns.assign(emitters, 0);
    m_textures.assign(emitters, nullptr);
    m_meshes.assign(emitters, nullptr);
    m_pending_seconds = 0.0;
    reset_parameters();
    if (m_effect == nullptr || cache == nullptr)
    {
        return;
    }
    for (size_t i = 0; i < emitters; ++i)
    {
        const assets::particle_render_settings& render = m_effect->emitters[i].render;
        if (!render.texture.empty())
        {
            try
            {
                m_textures[i] = cache->load_texture(core::os::utf8_path(render.texture), assets::color_space::srgb);
            }
            catch (const std::exception& error)
            {
                LOG_WRN("Particles: the texture '%s' of %s could not be loaded (%s)",
                        render.texture.c_str(),
                        m_effect_path.empty() ? "an effect" : m_effect_path.c_str(),
                        error.what());
            }
        }
        if (render.mode == assets::particle_render_mode::mesh && !render.mesh.empty())
        {
            m_meshes[i] = resolve_mesh_reference(*cache, render.mesh);
        }
    }
}

void runtime::particle_component::set_emitter_assets(size_t emitter,
                                                     std::shared_ptr<rendering_engine::texture_asset> texture,
                                                     std::shared_ptr<rendering_engine::mesh_asset> mesh)
{
    if (emitter >= m_textures.size())
    {
        return;
    }
    m_textures[emitter] = std::move(texture);
    m_meshes[emitter] = std::move(mesh);
}

void runtime::particle_component::play()
{
    for (rendering_engine::particle_spawner& spawner : m_spawners)
    {
        spawner.play();
    }
}

void runtime::particle_component::stop()
{
    for (rendering_engine::particle_spawner& spawner : m_spawners)
    {
        spawner.stop();
    }
}

void runtime::particle_component::clear()
{
    for (rendering_engine::particle_spawner& spawner : m_spawners)
    {
        spawner.clear();
    }
    std::fill(m_spawns.begin(), m_spawns.end(), 0u);
    ++m_clear_revision;
}

bool runtime::particle_component::is_playing() const noexcept
{
    for (size_t i = 0; i < m_spawners.size(); ++i)
    {
        if (m_spawners[i].emitting(m_effect->emitters[i]))
        {
            return true;
        }
    }
    return false;
}

bool runtime::particle_component::is_alive() const noexcept
{
    for (size_t i = 0; i < m_spawners.size(); ++i)
    {
        if (m_spawners[i].alive(m_effect->emitters[i]))
        {
            return true;
        }
    }
    return false;
}

bool runtime::particle_component::set_parameter(std::string_view name, float value)
{
    if (m_effect == nullptr)
    {
        return false;
    }
    const std::optional<uint32_t> index = assets::find_particle_parameter(*m_effect, name);
    if (!index.has_value() || m_effect->parameters[*index].kind != assets::particle_parameter_kind::number)
    {
        return false;
    }
    m_parameters[*index] = core::math::vec4{value, 0.0f, 0.0f, 0.0f};
    return true;
}

bool runtime::particle_component::set_parameter(std::string_view name, const core::math::vec4& value)
{
    if (m_effect == nullptr)
    {
        return false;
    }
    const std::optional<uint32_t> index = assets::find_particle_parameter(*m_effect, name);
    if (!index.has_value() || m_effect->parameters[*index].kind == assets::particle_parameter_kind::number)
    {
        return false;
    }
    m_parameters[*index] = value;
    if (m_effect->parameters[*index].kind == assets::particle_parameter_kind::vector)
    {
        m_parameters[*index].w = 0.0f;
    }
    return true;
}

std::optional<core::math::vec4> runtime::particle_component::parameter(std::string_view name) const
{
    if (m_effect == nullptr)
    {
        return std::nullopt;
    }
    const std::optional<uint32_t> index = assets::find_particle_parameter(*m_effect, name);
    if (!index.has_value())
    {
        return std::nullopt;
    }
    return m_parameters[*index];
}

void runtime::particle_component::reset_parameters()
{
    m_parameters.clear();
    if (m_effect != nullptr)
    {
        rendering_engine::default_particle_parameters(*m_effect, m_parameters);
    }
}
