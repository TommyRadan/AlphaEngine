// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/render_world.hpp>

#include <algorithm>
#include <cassert>
#include <optional>
#include <utility>

#include <assets/skin_bounds.hpp>
#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_origin.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/vertex_format_check.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    // True when @p candidate beats @p incumbent under the arbitration
    // rule: higher priority, else a main tag the incumbent lacks, else
    // (walking the proxies in creation order) simply being the later entry.
    bool outranks(const rendering_engine::camera_proxy& candidate, const rendering_engine::camera_proxy* incumbent)
    {
        if (incumbent == nullptr)
        {
            return true;
        }
        if (candidate.priority != incumbent->priority)
        {
            return candidate.priority > incumbent->priority;
        }
        return candidate.main || !incumbent->main;
    }
} // namespace

namespace rendering_engine
{
    bool skinned_bounds(const mesh_proxy& proxy, core::math::aabb& bounds)
    {
        const mesh_asset* geometry = proxy.source.mesh.get();
        if (geometry == nullptr)
        {
            return false;
        }
        const std::optional<core::math::aabb> local =
            assets::compute_skinned_bounds(geometry->joint_bounds, proxy.joints);
        if (!local.has_value())
        {
            return false;
        }
        bounds = proxy.source.placed ? core::math::transform(*local, proxy.world) : *local;
        return true;
    }
} // namespace rendering_engine

namespace
{
    // The box the passes cull @p proxy by, written to @p bounds; false for
    // a proxy that is never culled. A skinned proxy's bind-pose box does not
    // hold the posed mesh, so it is bounded by its per-joint boxes under the
    // current palette instead.
    bool culling_bounds(const rendering_engine::mesh_proxy& proxy, core::math::aabb& bounds)
    {
        const rendering_engine::mesh_description& source = proxy.source;
        if (source.mat != nullptr && source.mat->is_skinned())
        {
            return rendering_engine::skinned_bounds(proxy, bounds);
        }
        if (!source.bounds.has_value())
        {
            return false;
        }
        bounds = proxy.world_bounds;
        return true;
    }
} // namespace

void rendering_engine::render_world::quit()
{
    set_drawable_aspect(0.0f);
    m_debug_draw.clear();
}

void rendering_engine::render_world::begin_frame() noexcept
{
    m_in_frame = true;
}

void rendering_engine::render_world::end_frame() noexcept
{
    m_in_frame = false;
}

rendering_engine::mesh_proxy_handle rendering_engine::render_world::create_mesh(const mesh_description& source,
                                                                                const core::math::mat4& world)
{
    assert(!m_in_frame && "mesh proxies are created between frames");
    const mesh_proxy_handle created = m_meshes.insert(mesh_proxy{});
    set_mesh_source(created, source);
    set_mesh_world(created, world);
    return created;
}

void rendering_engine::render_world::destroy_mesh(mesh_proxy_handle mesh)
{
    assert(!m_in_frame && "mesh proxies are destroyed between frames");
    if (m_meshes.contains(mesh))
    {
        mark_mesh_dirty(mesh);
    }
    m_meshes.erase(mesh);
}

void rendering_engine::render_world::set_mesh_source(mesh_proxy_handle mesh, const mesh_description& source)
{
    mesh_proxy* proxy = m_meshes.get(mesh);
    if (proxy == nullptr)
    {
        return;
    }

    // A mismatch or a missing material is reported once per geometry and
    // material the proxy is given, not on every write of the same pair.
    if (proxy->source.mesh != source.mesh || proxy->source.mat != source.mat)
    {
        proxy->format_reported = false;
        if (source.mat == nullptr)
        {
            LOG_WRN("%s: no material; nothing is drawn", source.name);
        }
    }
    proxy->source = source;
    proxy->format_ok = true;
    if (source.check_format && source.mat != nullptr && source.mesh != nullptr)
    {
        proxy->format_ok = validate_vertex_format(*source.mat, *source.mesh, source.name, proxy->format_reported);
    }

    if (source.bounds.has_value())
    {
        proxy->world_bounds = source.placed ? core::math::transform(*source.bounds, proxy->world) : *source.bounds;
    }
    mark_mesh_dirty(mesh);
}

void rendering_engine::render_world::set_mesh_world(mesh_proxy_handle mesh, const core::math::mat4& world)
{
    mesh_proxy* proxy = m_meshes.get(mesh);
    if (proxy == nullptr)
    {
        return;
    }
    proxy->world = world;
    proxy->normal = normal_matrix(world);
    proxy->mirrored = is_mirrored(world);
    if (proxy->source.bounds.has_value() && proxy->source.placed)
    {
        proxy->world_bounds = core::math::transform(*proxy->source.bounds, world);
    }
    mark_mesh_dirty(mesh);
}

void rendering_engine::render_world::set_mesh_visible(mesh_proxy_handle mesh, bool visible)
{
    if (mesh_proxy* proxy = m_meshes.get(mesh))
    {
        proxy->visible = visible;
    }
}

void rendering_engine::render_world::set_mesh_joints(mesh_proxy_handle mesh, std::span<const core::math::mat4> joints)
{
    if (mesh_proxy* proxy = m_meshes.get(mesh))
    {
        proxy->joints.assign(joints.begin(), joints.end());
        ++proxy->joints_revision;
        mark_mesh_dirty(mesh);
    }
}

void rendering_engine::render_world::set_mesh_morph_weights(mesh_proxy_handle mesh, std::span<const float> weights)
{
    if (mesh_proxy* proxy = m_meshes.get(mesh))
    {
        proxy->morph_weights.assign(weights.begin(), weights.end());
        ++proxy->morph_revision;
        mark_mesh_dirty(mesh);
    }
}

void rendering_engine::render_world::write_mesh_instances(mesh_proxy_handle mesh,
                                                          std::span<const mesh_instance> records,
                                                          uint32_t changed_begin,
                                                          uint32_t changed_end,
                                                          const mesh_indirect_args& args)
{
    write_mesh_instances(mesh, records, {}, changed_begin, changed_end, args);
}

void rendering_engine::render_world::write_mesh_instances(mesh_proxy_handle mesh,
                                                          std::span<const mesh_instance> records,
                                                          std::span<const instance_animation> animations,
                                                          uint32_t changed_begin,
                                                          uint32_t changed_end,
                                                          const mesh_indirect_args& args)
{
    mesh_proxy* proxy = m_meshes.get(mesh);
    if (proxy == nullptr)
    {
        return;
    }
    if (!animations.empty() && animations.size() != records.size())
    {
        LOG_ERR("render world: %zu instance animations for %zu instance records of '%s' are dropped",
                animations.size(),
                records.size(),
                proxy->source.name);
        animations = {};
    }
    mesh_instances& snapshot = proxy->instances;
    const auto slots = static_cast<uint32_t>(records.size());
    if (snapshot.records.size() != records.size() || snapshot.animations.empty() != animations.empty())
    {
        // A new slot count or record layout: every record is copied, and the
        // renderer reallocates its stream and uploads it whole on its own.
        snapshot.records.assign(records.begin(), records.end());
        snapshot.animations.assign(animations.begin(), animations.end());
        changed_begin = 0;
        changed_end = slots;
    }
    else
    {
        changed_end = std::min(changed_end, slots);
        if (changed_begin < changed_end)
        {
            std::copy(records.begin() + changed_begin,
                      records.begin() + changed_end,
                      snapshot.records.begin() + changed_begin);
            if (!animations.empty())
            {
                std::copy(animations.begin() + changed_begin,
                          animations.begin() + changed_end,
                          snapshot.animations.begin() + changed_begin);
            }
        }
    }
    if (changed_begin < changed_end)
    {
        if (snapshot.dirty_begin == snapshot.dirty_end)
        {
            snapshot.dirty_begin = changed_begin;
            snapshot.dirty_end = changed_end;
        }
        else
        {
            snapshot.dirty_begin = std::min(snapshot.dirty_begin, changed_begin);
            snapshot.dirty_end = std::max(snapshot.dirty_end, changed_end);
        }
    }
    snapshot.args = args;
}

void rendering_engine::render_world::mark_mesh_dirty(mesh_proxy_handle mesh)
{
    if (mesh.index >= m_dirty_generation.size())
    {
        m_dirty_generation.resize(static_cast<std::size_t>(mesh.index) + 1, 0);
    }
    if (m_dirty_generation[mesh.index] == mesh.generation)
    {
        return;
    }
    // A slot queued under an older generation is queued again: the update
    // takes the older proxy out of the index before it indexes this one.
    m_dirty_generation[mesh.index] = mesh.generation;
    m_dirty_meshes.push_back(mesh);
}

void rendering_engine::render_world::update_spatial_index()
{
    if (m_dirty_meshes.empty())
    {
        return;
    }
    PROFILE_SCOPE("spatial index update");
    if (!m_all_meshes_changed)
    {
        m_changed_meshes.insert(m_changed_meshes.end(), m_dirty_meshes.begin(), m_dirty_meshes.end());
        if (m_changed_meshes.size() > 4 * m_meshes.size() + 1024)
        {
            m_changed_meshes.clear();
            m_all_meshes_changed = true;
        }
    }
    for (const mesh_proxy_handle handle : m_dirty_meshes)
    {
        m_dirty_generation[handle.index] = 0;
        if (handle.index >= m_indexed_generation.size())
        {
            m_indexed_generation.resize(static_cast<std::size_t>(handle.index) + 1, 0);
        }
        uint32_t& indexed = m_indexed_generation[handle.index];

        mesh_proxy* proxy = m_meshes.get(handle);
        if (proxy == nullptr)
        {
            // Destroyed: leave the index, unless a newer proxy of the same
            // slot took the item over.
            if (indexed == handle.generation)
            {
                m_index.remove(handle.index);
                indexed = 0;
            }
            continue;
        }

        proxy->cull_bounded = culling_bounds(*proxy, proxy->cull_bounds);
        if (proxy->cull_bounded && !proxy->source.overlay)
        {
            m_index.insert_or_update(
                handle.index, proxy->cull_bounds, proxy->source.layer_mask, proxy->source.casts_shadow);
            indexed = handle.generation;
        }
        else if (indexed != 0)
        {
            m_index.remove(handle.index);
            indexed = 0;
        }
    }
    m_dirty_meshes.clear();
}

template<class Overlaps>
void rendering_engine::render_world::collect_meshes(const Overlaps& overlaps,
                                                    scene_index_filter filter,
                                                    std::vector<mesh_proxy_handle>& out)
{
    update_spatial_index();
    out.clear();
    m_index.visit(overlaps, filter, [&](uint32_t id) { out.push_back({id, m_indexed_generation[id]}); });
    std::sort(out.begin(),
              out.end(),
              [](const mesh_proxy_handle& a, const mesh_proxy_handle& b) { return a.index < b.index; });
}

void rendering_engine::render_world::query_meshes(const core::math::aabb& box,
                                                  std::vector<mesh_proxy_handle>& out,
                                                  scene_index_filter filter)
{
    collect_meshes([&box](const core::math::aabb& bounds) { return boxes_overlap(bounds, box); }, filter, out);
}

void rendering_engine::render_world::query_meshes(const core::math::frustum& view,
                                                  std::vector<mesh_proxy_handle>& out,
                                                  scene_index_filter filter)
{
    collect_meshes([&view](const core::math::aabb& bounds) { return view.intersects(bounds); }, filter, out);
}

rendering_engine::ui_proxy_handle rendering_engine::render_world::create_ui_element(ui_element_data data)
{
    assert(!m_in_frame && "UI proxies are created between frames");
    ui_proxy proxy{};
    proxy.data = std::move(data);
    proxy.revision = 1;
    return m_ui_elements.insert(std::move(proxy));
}

void rendering_engine::render_world::destroy_ui_element(ui_proxy_handle element)
{
    assert(!m_in_frame && "UI proxies are destroyed between frames");
    m_ui_elements.erase(element);
}

void rendering_engine::render_world::set_ui_element(ui_proxy_handle element, ui_element_data data)
{
    if (ui_proxy* proxy = m_ui_elements.get(element))
    {
        proxy->data = std::move(data);
        ++proxy->revision;
    }
}

const rendering_engine::ui_proxy* rendering_engine::render_world::ui_element(ui_proxy_handle element) const noexcept
{
    return m_ui_elements.get(element);
}

rendering_engine::ui_canvas_handle rendering_engine::render_world::create_ui_canvas(ui_canvas canvas)
{
    assert(!m_in_frame && "UI canvases are created between frames");
    return m_ui_canvases.insert(std::move(canvas));
}

void rendering_engine::render_world::destroy_ui_canvas(ui_canvas_handle canvas)
{
    assert(!m_in_frame && "UI canvases are destroyed between frames");
    m_ui_canvases.erase(canvas);
}

void rendering_engine::render_world::set_ui_canvas(ui_canvas_handle handle, ui_canvas canvas)
{
    assert(!m_in_frame && "UI canvases change between frames");
    if (ui_canvas* existing = m_ui_canvases.get(handle))
    {
        *existing = std::move(canvas);
    }
}

const rendering_engine::ui_canvas*
rendering_engine::render_world::find_ui_canvas(ui_canvas_handle canvas) const noexcept
{
    return m_ui_canvases.get(canvas);
}

rendering_engine::mesh_proxy* rendering_engine::render_world::mesh(mesh_proxy_handle mesh) noexcept
{
    return m_meshes.get(mesh);
}

const rendering_engine::mesh_proxy* rendering_engine::render_world::mesh(mesh_proxy_handle mesh) const noexcept
{
    return m_meshes.get(mesh);
}

rendering_engine::reflection_probe_proxy_handle
rendering_engine::render_world::create_reflection_probe(const reflection_probe_proxy& proxy)
{
    assert(!m_in_frame && "reflection probe proxies are created between frames");
    return m_reflection_probes.insert(proxy);
}

void rendering_engine::render_world::destroy_reflection_probe(reflection_probe_proxy_handle probe)
{
    assert(!m_in_frame && "reflection probe proxies are destroyed between frames");
    m_reflection_probes.erase(probe);
}

rendering_engine::reflection_probe_proxy*
rendering_engine::render_world::reflection_probe(reflection_probe_proxy_handle probe) noexcept
{
    return m_reflection_probes.get(probe);
}

const rendering_engine::reflection_probe_proxy*
rendering_engine::render_world::reflection_probe(reflection_probe_proxy_handle probe) const noexcept
{
    return m_reflection_probes.get(probe);
}

rendering_engine::irradiance_volume_proxy_handle
rendering_engine::render_world::create_irradiance_volume(const irradiance_volume_proxy& proxy)
{
    assert(!m_in_frame && "irradiance volume proxies are created between frames");
    return m_irradiance_volumes.insert(proxy);
}

void rendering_engine::render_world::destroy_irradiance_volume(irradiance_volume_proxy_handle volume)
{
    assert(!m_in_frame && "irradiance volume proxies are destroyed between frames");
    m_irradiance_volumes.erase(volume);
}

rendering_engine::irradiance_volume_proxy*
rendering_engine::render_world::irradiance_volume(irradiance_volume_proxy_handle volume) noexcept
{
    return m_irradiance_volumes.get(volume);
}

const rendering_engine::irradiance_volume_proxy*
rendering_engine::render_world::irradiance_volume(irradiance_volume_proxy_handle volume) const noexcept
{
    return m_irradiance_volumes.get(volume);
}

rendering_engine::decal_proxy_handle rendering_engine::render_world::create_decal(const decal_proxy& proxy)
{
    assert(!m_in_frame && "decal proxies are created between frames");
    return m_decals.insert(proxy);
}

void rendering_engine::render_world::destroy_decal(decal_proxy_handle decal)
{
    assert(!m_in_frame && "decal proxies are destroyed between frames");
    m_decals.erase(decal);
}

rendering_engine::decal_proxy* rendering_engine::render_world::decal(decal_proxy_handle decal) noexcept
{
    return m_decals.get(decal);
}

const rendering_engine::decal_proxy* rendering_engine::render_world::decal(decal_proxy_handle decal) const noexcept
{
    return m_decals.get(decal);
}

rendering_engine::particle_proxy_handle
rendering_engine::render_world::create_particle_effect(const particle_proxy& proxy)
{
    assert(!m_in_frame && "particle effect proxies are created between frames");
    particle_proxy added = proxy;
    added.id = m_next_particle_effect_id++;
    return m_particle_effects.insert(std::move(added));
}

void rendering_engine::render_world::destroy_particle_effect(particle_proxy_handle effect)
{
    assert(!m_in_frame && "particle effect proxies are destroyed between frames");
    m_particle_effects.erase(effect);
}

rendering_engine::particle_proxy* rendering_engine::render_world::particle_effect(particle_proxy_handle effect) noexcept
{
    return m_particle_effects.get(effect);
}

const rendering_engine::particle_proxy*
rendering_engine::render_world::particle_effect(particle_proxy_handle effect) const noexcept
{
    return m_particle_effects.get(effect);
}

void rendering_engine::render_world::collect_drawn_decals(std::vector<const decal_proxy*>& out) const
{
    out.clear();
    for (const decal_proxy& proxy : m_decals.values())
    {
        if (proxy.active && proxy.settings.enabled)
        {
            out.push_back(&proxy);
        }
    }
}

rendering_engine::volume_proxy_handle rendering_engine::render_world::create_volume(const volume_proxy& proxy)
{
    assert(!m_in_frame && "volume proxies are created between frames");
    return m_volumes.insert(proxy);
}

void rendering_engine::render_world::destroy_volume(volume_proxy_handle volume)
{
    assert(!m_in_frame && "volume proxies are destroyed between frames");
    m_volumes.erase(volume);
}

rendering_engine::volume_proxy* rendering_engine::render_world::volume(volume_proxy_handle volume) noexcept
{
    return m_volumes.get(volume);
}

const rendering_engine::volume_proxy* rendering_engine::render_world::volume(volume_proxy_handle volume) const noexcept
{
    return m_volumes.get(volume);
}

void rendering_engine::render_world::collect_drawn_volumes(std::vector<const volume_proxy*>& out) const
{
    out.clear();
    for (const volume_proxy& proxy : m_volumes.values())
    {
        if (volume_drawn(proxy))
        {
            out.push_back(&proxy);
        }
    }
}

rendering_engine::fluid_proxy_handle rendering_engine::render_world::create_fluid(const fluid_proxy& proxy)
{
    assert(!m_in_frame && "fluid proxies are created between frames");
    fluid_proxy added = proxy;
    added.id = m_next_fluid_id++;
    return m_fluids.insert(added);
}

void rendering_engine::render_world::destroy_fluid(fluid_proxy_handle fluid)
{
    assert(!m_in_frame && "fluid proxies are destroyed between frames");
    m_fluids.erase(fluid);
}

rendering_engine::fluid_proxy* rendering_engine::render_world::fluid(fluid_proxy_handle fluid) noexcept
{
    return m_fluids.get(fluid);
}

const rendering_engine::fluid_proxy* rendering_engine::render_world::fluid(fluid_proxy_handle fluid) const noexcept
{
    return m_fluids.get(fluid);
}

void rendering_engine::render_world::collect_drawn_fluids(std::vector<const fluid_proxy*>& out) const
{
    out.clear();
    for (const fluid_proxy& proxy : m_fluids.values())
    {
        if (proxy.active && proxy.enabled)
        {
            out.push_back(&proxy);
        }
    }
}

rendering_engine::hair_proxy_handle rendering_engine::render_world::create_hair(const hair_proxy& proxy)
{
    assert(!m_in_frame && "hair proxies are created between frames");
    hair_proxy added = proxy;
    added.id = m_next_hair_id++;
    return m_hair.insert(added);
}

void rendering_engine::render_world::destroy_hair(hair_proxy_handle hair)
{
    assert(!m_in_frame && "hair proxies are destroyed between frames");
    m_hair.erase(hair);
}

rendering_engine::hair_proxy* rendering_engine::render_world::hair(hair_proxy_handle hair) noexcept
{
    return m_hair.get(hair);
}

const rendering_engine::hair_proxy* rendering_engine::render_world::hair(hair_proxy_handle hair) const noexcept
{
    return m_hair.get(hair);
}

void rendering_engine::render_world::collect_drawn_hair(std::vector<const hair_proxy*>& out) const
{
    out.clear();
    for (const hair_proxy& proxy : m_hair.values())
    {
        if (proxy.active && proxy.enabled && proxy.strands != nullptr && proxy.strands->guides.count() > 0)
        {
            out.push_back(&proxy);
        }
    }
}

rendering_engine::light_proxy_handle rendering_engine::render_world::create_light(const light_proxy& proxy,
                                                                                  bool enabled)
{
    assert(!m_in_frame && "light proxies are created between frames");
    const light_proxy_handle created = m_lights.insert(proxy);
    if (enabled)
    {
        m_enabled_lights.push_back(created);
    }
    return created;
}

void rendering_engine::render_world::destroy_light(light_proxy_handle light)
{
    assert(!m_in_frame && "light proxies are destroyed between frames");
    m_enabled_lights.erase(std::remove(m_enabled_lights.begin(), m_enabled_lights.end(), light),
                           m_enabled_lights.end());
    m_lights.erase(light);
}

void rendering_engine::render_world::set_light_enabled(light_proxy_handle light, bool enabled)
{
    if (!m_lights.contains(light) || is_light_enabled(light) == enabled)
    {
        return;
    }
    if (enabled)
    {
        m_enabled_lights.push_back(light);
    }
    else
    {
        m_enabled_lights.erase(std::remove(m_enabled_lights.begin(), m_enabled_lights.end(), light),
                               m_enabled_lights.end());
    }
}

bool rendering_engine::render_world::is_light_enabled(light_proxy_handle light) const noexcept
{
    return std::find(m_enabled_lights.begin(), m_enabled_lights.end(), light) != m_enabled_lights.end();
}

rendering_engine::light_proxy* rendering_engine::render_world::light(light_proxy_handle light) noexcept
{
    return m_lights.get(light);
}

const rendering_engine::light_proxy* rendering_engine::render_world::light(light_proxy_handle light) const noexcept
{
    return m_lights.get(light);
}

void rendering_engine::render_world::collect_enabled_lights(std::vector<const light_proxy*>& out) const
{
    out.clear();
    out.reserve(m_enabled_lights.size());
    for (const light_proxy_handle handle : m_enabled_lights)
    {
        if (const light_proxy* proxy = m_lights.get(handle))
        {
            out.push_back(proxy);
        }
    }
}

void rendering_engine::render_world::collect_enabled_lights(std::vector<const light_proxy*>& out,
                                                            std::vector<uint64_t>& keys) const
{
    out.clear();
    keys.clear();
    out.reserve(m_enabled_lights.size());
    keys.reserve(m_enabled_lights.size());
    for (const light_proxy_handle handle : m_enabled_lights)
    {
        if (const light_proxy* proxy = m_lights.get(handle))
        {
            out.push_back(proxy);
            keys.push_back((static_cast<uint64_t>(handle.index) << 32) | handle.generation);
        }
    }
}

rendering_engine::camera_proxy_handle rendering_engine::render_world::create_camera(const camera_proxy& proxy)
{
    assert(!m_in_frame && "camera proxies are created between frames");
    return m_cameras.insert(proxy);
}

void rendering_engine::render_world::destroy_camera(camera_proxy_handle camera)
{
    assert(!m_in_frame && "camera proxies are destroyed between frames");
    m_cameras.erase(camera);
}

rendering_engine::camera_proxy* rendering_engine::render_world::camera(camera_proxy_handle camera) noexcept
{
    return m_cameras.get(camera);
}

const rendering_engine::camera_proxy* rendering_engine::render_world::camera(camera_proxy_handle camera) const noexcept
{
    return m_cameras.get(camera);
}

rendering_engine::camera_proxy_handle rendering_engine::render_world::active_camera() const
{
    const std::span<const camera_proxy> cameras = m_cameras.values();
    const camera_proxy* best = nullptr;
    camera_proxy_handle winner{};
    for (std::size_t i = 0; i < cameras.size(); ++i)
    {
        if (cameras[i].enabled && !cameras[i].own_view() && outranks(cameras[i], best))
        {
            best = &cameras[i];
            winner = m_cameras.handle_at(i);
        }
    }
    return winner;
}

rendering_engine::camera_proxy_handle rendering_engine::render_world::main_camera() const
{
    const std::span<const camera_proxy> cameras = m_cameras.values();
    const camera_proxy* best = nullptr;
    camera_proxy_handle winner{};
    for (std::size_t i = 0; i < cameras.size(); ++i)
    {
        if (cameras[i].enabled && cameras[i].main && outranks(cameras[i], best))
        {
            best = &cameras[i];
            winner = m_cameras.handle_at(i);
        }
    }
    return winner;
}

bool rendering_engine::render_world::update_render_origin(const core::math::dvec3& eye)
{
    const core::math::dvec3 next = next_render_origin(m_render_origin, eye);
    if (next == m_render_origin)
    {
        return false;
    }
    set_render_origin(next);
    return true;
}

void rendering_engine::render_world::set_render_origin(const core::math::dvec3& origin)
{
    if (origin == m_render_origin)
    {
        return;
    }
    const core::math::vec3 shift = core::math::relative_to(origin, m_render_origin);
    m_pending_origin_shift += origin - m_render_origin;
    m_render_origin = origin;
    ++m_origin_revision;

    // Render space moved by `shift`: every pose kept here moves the other
    // way. Owners write theirs again relative to the new origin before the
    // frame (they watch origin_revision), at the double's precision; this
    // keeps what they do not write in its place, and the poses of the
    // frame before in step with this frame's.
    const core::math::mat4 back = core::math::translate(-shift);
    const std::span<mesh_proxy> meshes = m_meshes.values();
    for (std::size_t index = 0; index < meshes.size(); ++index)
    {
        mesh_proxy& proxy = meshes[index];
        proxy.previous_world = back * proxy.previous_world;
        set_mesh_world(m_meshes.handle_at(index), back * proxy.world);
        if (!proxy.source.placed && proxy.source.bounds.has_value())
        {
            proxy.source.bounds = core::math::transform(*proxy.source.bounds, back);
            proxy.world_bounds = *proxy.source.bounds;
        }
        mesh_instances& snapshot = proxy.instances;
        for (mesh_instance& record : snapshot.records)
        {
            record.model.m[12] -= shift.x;
            record.model.m[13] -= shift.y;
            record.model.m[14] -= shift.z;
        }
        if (!snapshot.records.empty())
        {
            snapshot.dirty_begin = 0;
            snapshot.dirty_end = static_cast<uint32_t>(snapshot.records.size());
        }
    }
    for (particle_proxy& proxy : m_particle_effects.values())
    {
        proxy.world = back * proxy.world;
        proxy.previous_world = back * proxy.previous_world;
    }
    for (light_proxy& proxy : m_lights.values())
    {
        proxy.position -= shift;
    }
    for (decal_proxy& proxy : m_decals.values())
    {
        place_decal(back * proxy.world, proxy);
    }
    for (volume_proxy& proxy : m_volumes.values())
    {
        proxy.world = back * proxy.world;
    }
    for (fluid_proxy& proxy : m_fluids.values())
    {
        proxy.world = back * proxy.world;
    }
    // The guides' stepped points are not carried across: the hair starts
    // again at rest where its moved frames put it.
    for (hair_proxy& proxy : m_hair.values())
    {
        for (core::math::mat4& frame : proxy.frames)
        {
            frame = back * frame;
        }
        for (hair_capsule& capsule : proxy.simulation.capsules)
        {
            capsule.a -= shift;
            capsule.b -= shift;
        }
        ++proxy.origin_serial;
    }
    for (camera_proxy& proxy : m_cameras.values())
    {
        proxy.world = back * proxy.world;
        proxy.view = view_matrix_from_world(proxy.world);
        proxy.frustum = core::math::frustum::from_view_projection(proxy.projection * proxy.view);
    }
    for (reflection_probe_proxy& proxy : m_reflection_probes.values())
    {
        proxy.world = back * proxy.world;
    }
    for (irradiance_volume_proxy& proxy : m_irradiance_volumes.values())
    {
        proxy.world = back * proxy.world;
    }
}

core::math::vec3 rendering_engine::render_world::take_origin_shift() noexcept
{
    const core::math::vec3 shift = m_pending_origin_shift;
    m_pending_origin_shift = core::math::dvec3{};
    return shift;
}

void rendering_engine::render_world::set_drawable_aspect(float aspect_ratio)
{
    m_drawable_aspect = aspect_ratio > 0.0f ? aspect_ratio : 0.0f;
    if (aspect_ratio > 0.0f)
    {
        ++m_aspect_revision;
    }
}

void rendering_engine::render_world::set_environment(const environment_probe* probe)
{
    m_environment = probe;
}

rendering_engine::gpu::texture rendering_engine::render_world::environment_brdf_lut() const
{
    return m_environment != nullptr ? m_environment->brdf_lut() : gpu::texture{};
}

void rendering_engine::render_world::set_fog(const fog_settings& fog)
{
    m_fog = fog;
}

void rendering_engine::render_world::set_atmosphere(const atmosphere_settings& atmosphere)
{
    m_atmosphere = atmosphere;
}

void rendering_engine::render_world::set_clouds(const cloud_settings& clouds)
{
    m_clouds = clouds;
}

void rendering_engine::render_world::set_wind(wind_field wind, double time)
{
    m_wind = std::move(wind);
    m_wind_time = time;
}
