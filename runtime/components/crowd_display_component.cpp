// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "crowd"

#include <runtime/components/crowd_display_component.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <assets/animation_texture.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/trs.hpp>
#include <core/time.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/instanced_mesh.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/animated_instances_component.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/gaits.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    namespace math = core::math;
    using runtime::crowd::display_band;

    // A copy's transform: at the agent's feet, turned about +Z by yaw (+X forward), its origin at offset from them.
    math::mat4 mesh_transform(const math::dvec3& position, float yaw, const math::vec3& offset)
    {
        return math::translate(math::vec3{position}) * math::rotate(yaw, math::vec3{0.0f, 0.0f, 1.0f}) *
               math::translate(offset);
    }

    // A card's transform: the XY plane facing +Z stood up on the agent's feet, its face turned to the camera
    // about +Z, width by height.
    math::mat4 card_transform(const math::dvec3& position, const math::dvec3& camera, float width, float height)
    {
        math::vec3 toward = math::relative_to(camera, position);
        toward.z = 0.0f;
        const float length = std::sqrt(math::dot(toward, toward));
        toward = length > 1.0e-4f ? toward * (1.0f / length) : math::vec3{1.0f, 0.0f, 0.0f};
        const math::vec3 up{0.0f, 0.0f, 1.0f};
        const math::vec3 right = math::cross(up, toward);
        const math::vec3 center = math::vec3{position} + up * (0.5f * height);
        math::mat4 out{1.0f};
        float* m = out.data();
        m[0] = right.x * width;
        m[1] = right.y * width;
        m[2] = right.z * width;
        m[4] = up.x * height;
        m[5] = up.y * height;
        m[6] = up.z * height;
        m[8] = toward.x;
        m[9] = toward.y;
        m[10] = toward.z;
        m[12] = center.x;
        m[13] = center.y;
        m[14] = center.z;
        return out;
    }

    // The active camera's world position, or nothing without one.
    std::optional<math::dvec3> camera_position(const rendering_engine::render_world& world)
    {
        const rendering_engine::camera_proxy* camera = world.camera(world.active_camera());
        if (camera == nullptr)
        {
            return std::nullopt;
        }
        const float* m = camera->world.data();
        return world.render_origin() + math::dvec3{math::vec3{m[12], m[13], m[14]}};
    }
} // namespace

runtime::crowd_display_component::crowd_display_component() = default;

// The proxies go in on_destroy, which the scene calls before it frees the component.
runtime::crowd_display_component::~crowd_display_component() = default;

runtime::crowd_display_component::crowd_display_component(crowd_display_component&&) noexcept = default;
runtime::crowd_display_component&
runtime::crowd_display_component::operator=(crowd_display_component&&) noexcept = default;

runtime::crowd_display_component runtime::crowd_display_component::clone() const
{
    crowd_display_component copy;
    copy.archetype = archetype;
    copy.bands = bands;
    copy.mesh_offset = mesh_offset;
    copy.impostor_width = impostor_width;
    copy.impostor_height = impostor_height;
    copy.max_instances = max_instances;
    copy.m_near_mesh = m_near_mesh;
    copy.m_near_material = m_near_material;
    copy.m_mid_mesh = m_mid_mesh;
    copy.m_mid_material = m_mid_material;
    copy.m_impostor_material = m_impostor_material;
    copy.near_model = near_model;
    copy.near_animation = near_animation;
    copy.near_gaits = near_gaits;
    copy.near_fade = near_fade;
    copy.m_given_texture = m_given_texture;
    copy.m_given_model = m_given_model;
    copy.m_given_reference = m_given_reference;
    return copy;
}

void runtime::crowd_display_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    m_world = scene != nullptr ? scene->world() : nullptr;
    m_active = owner.is_effective_active();
}

void runtime::crowd_display_component::on_destroy()
{
    drop_animated();
    destroy_proxies();
    m_near = band_draw{};
    m_mid = band_draw{};
    m_impostor = band_draw{};
    m_world = nullptr;
}

void runtime::crowd_display_component::on_active_changed(node& owner, bool active)
{
    m_active = active;
    if (!active)
    {
        destroy_proxies();
    }
    if (m_animated != nullptr)
    {
        m_animated->on_active_changed(owner, active);
    }
}

const std::shared_ptr<rendering_engine::mesh_asset>& runtime::crowd_display_component::near_mesh() const noexcept
{
    return m_near_mesh;
}

void runtime::crowd_display_component::set_near_mesh(std::shared_ptr<rendering_engine::mesh_asset> mesh)
{
    m_near_mesh = std::move(mesh);
}

const std::shared_ptr<rendering_engine::material>& runtime::crowd_display_component::near_material() const noexcept
{
    return m_near_material;
}

void runtime::crowd_display_component::set_near_material(std::shared_ptr<rendering_engine::material> material)
{
    m_near_material = std::move(material);
}

const std::shared_ptr<rendering_engine::mesh_asset>& runtime::crowd_display_component::mid_mesh() const noexcept
{
    return m_mid_mesh;
}

void runtime::crowd_display_component::set_mid_mesh(std::shared_ptr<rendering_engine::mesh_asset> mesh)
{
    m_mid_mesh = std::move(mesh);
}

const std::shared_ptr<rendering_engine::material>& runtime::crowd_display_component::mid_material() const noexcept
{
    return m_mid_material;
}

void runtime::crowd_display_component::set_mid_material(std::shared_ptr<rendering_engine::material> material)
{
    m_mid_material = std::move(material);
}

const std::shared_ptr<rendering_engine::material>& runtime::crowd_display_component::impostor_material() const noexcept
{
    return m_impostor_material;
}

void runtime::crowd_display_component::set_impostor_material(std::shared_ptr<rendering_engine::material> material)
{
    m_impostor_material = std::move(material);
}

std::optional<float> runtime::crowd_display_component::heading(crowd::agent_handle agent) const noexcept
{
    if (agent.slot >= m_slots.size() || m_slots[agent.slot].generation != agent.generation || agent.generation == 0)
    {
        return std::nullopt;
    }
    return m_slots[agent.slot].heading;
}

std::uint32_t runtime::crowd_display_component::drawn(crowd::display_band band) const noexcept
{
    switch (band)
    {
    case display_band::near:
        return static_cast<std::uint32_t>(m_animating ? m_copy_slots.size() : m_near.transforms.size());
    case display_band::mid:
        return static_cast<std::uint32_t>(m_mid.transforms.size());
    case display_band::impostor:
        return static_cast<std::uint32_t>(m_impostor.transforms.size());
    case display_band::hidden:
        break;
    }
    return 0;
}

void runtime::crowd_display_component::extract(node& owner)
{
    const engine_services* services = services_of(owner);
    if (m_world == nullptr || services == nullptr || services->crowds == nullptr)
    {
        return;
    }
    const crowd::crowd_world& crowds = *services->crowds;
    const std::optional<math::dvec3> camera = camera_position(*m_world);
    // Animated once the copies have what they draw with and a gait to play; until then, and when a source fails,
    // the near band draws its mesh.
    bool animated = sync_animated(owner);
    if (animated)
    {
        // Loaded and its draws made first, so a model that loads but cannot be drawn hands the band back to the mesh
        // in this frame.
        m_animated->prepare(owner);
        resolve_gaits();
        animated = m_animated->can_draw() && !m_gait_clips.empty();
    }
    m_animating = animated;
    // The node's matrix undone once for every copy: the copies stand where their agents are in the world.
    const math::dmat4 owner_inverse = math::inverse(owner.world_matrix());
    const math::trs owner_turn = math::to_trs(math::relative_to(owner_inverse, math::get_translation(owner_inverse)));
    std::size_t copies_drawn = 0;
    ++m_frame;

    std::optional<crowd::archetype_id> only;
    if (!archetype.empty())
    {
        only = crowds.find_archetype(archetype);
    }
    m_near.transforms.clear();
    m_mid.transforms.clear();
    m_impostor.transforms.clear();
    const bool cards = m_impostor_material != nullptr;
    crowds.each(
        [&](const crowd::agent_view& agent)
        {
            if (agent.promoted || (!archetype.empty() && (!only || agent.archetype != *only)))
            {
                return;
            }
            const std::uint32_t slot = agent.handle.slot;
            if (slot >= m_slots.size())
            {
                m_slots.resize(slot + 1);
            }
            if (m_slots[slot].generation != agent.handle.generation)
            {
                // The agent that held the slot went: its copy goes with it.
                remove_copy(slot);
                m_slots[slot] = slot_state{.generation = agent.handle.generation};
            }
            slot_state& state = m_slots[slot];
            float& heading = state.heading;
            if (agent.velocity.x * agent.velocity.x + agent.velocity.y * agent.velocity.y > 1.0e-4f)
            {
                heading = std::atan2(agent.velocity.y, agent.velocity.x);
            }
            display_band& band = state.band;
            band = camera ? crowd::select_display_band(math::distance(agent.position, *camera), bands, band)
                          : display_band::near;
            switch (band)
            {
            case display_band::near:
                if (animated)
                {
                    if (copies_drawn < max_instances && animate(slot, agent, owner_inverse, owner_turn))
                    {
                        ++copies_drawn;
                    }
                }
                else if (m_near.transforms.size() < max_instances)
                {
                    m_near.transforms.push_back(mesh_transform(agent.position, heading, mesh_offset));
                }
                break;
            case display_band::mid:
                if (m_mid.transforms.size() < max_instances)
                {
                    m_mid.transforms.push_back(mesh_transform(agent.position, heading, mesh_offset));
                }
                break;
            case display_band::impostor:
                if (cards && camera && m_impostor.transforms.size() < max_instances)
                {
                    m_impostor.transforms.push_back(
                        card_transform(agent.position, *camera, impostor_width, impostor_height));
                }
                break;
            case display_band::hidden:
                break;
            }
        });

    // Each copy not drawn this frame goes, its agent out of the band, promoted, gone or past the cap; last first, so a
    // copy moved into a freed index has been kept.
    for (std::size_t index = m_copy_slots.size(); index-- > 0;)
    {
        const std::uint32_t slot = m_copy_slots[index];
        if (m_slots[slot].seen != m_frame)
        {
            remove_copy(slot);
        }
    }

    if (!m_active)
    {
        return;
    }
    // Extracted while it draws nothing too, so it loads its sources and makes its draws.
    if (m_animated != nullptr)
    {
        m_animated->advance(services->time != nullptr ? services->time->delta_time() : 0.0);
        m_animated->extract(owner);
    }
    if (m_card == nullptr && cards && services->assets != nullptr)
    {
        m_card = resolve_mesh_reference(*services->assets,
                                        assets::mesh_generators::cache_key(assets::mesh_generators::plane{}));
    }
    update_draw(m_near, animated ? nullptr : m_near_mesh, m_near_material, true, services);
    update_draw(m_mid,
                m_mid_mesh != nullptr ? m_mid_mesh : m_near_mesh,
                m_mid_material != nullptr ? m_mid_material : m_near_material,
                true,
                services);
    update_draw(m_impostor, m_card, m_impostor_material, false, services);

    if constexpr (rendering_engine::debug_draw::enabled)
    {
        if (crowds.debug_draw() && camera)
        {
            const math::vec3 center = math::vec3{*camera};
            const math::vec3 colors[3] = {{0.3f, 0.9f, 0.3f}, {0.9f, 0.8f, 0.2f}, {0.9f, 0.3f, 0.3f}};
            const float distances[3] = {bands.mid_distance, bands.impostor_distance, bands.max_distance};
            constexpr int segments = 64;
            for (int ring = 0; ring < 3; ++ring)
            {
                // A circle about the camera, a band's edge, lifted as the crowd lifts its own rings.
                for (int segment = 0; segment < segments; ++segment)
                {
                    const float a = 6.2831853f * static_cast<float>(segment) / segments;
                    const float b = 6.2831853f * static_cast<float>(segment + 1) / segments;
                    const math::vec3 from{center.x + distances[ring] * std::cos(a),
                                          center.y + distances[ring] * std::sin(a),
                                          center.z + 0.1f};
                    const math::vec3 to{center.x + distances[ring] * std::cos(b),
                                        center.y + distances[ring] * std::sin(b),
                                        center.z + 0.1f};
                    rendering_engine::debug_draw::line(*m_world, from, to, colors[ring]);
                }
            }
        }
    }
}

void runtime::crowd_display_component::update_draw(band_draw& draw,
                                                   const std::shared_ptr<rendering_engine::mesh_asset>& mesh,
                                                   const std::shared_ptr<rendering_engine::material>& material,
                                                   bool default_material,
                                                   const engine_services* services)
{
    if (mesh == nullptr || (material == nullptr && !default_material))
    {
        destroy_proxy(m_world, draw);
        draw.source.reset();
        draw.mesh = nullptr;
        draw.requested = nullptr;
        draw.material = nullptr;
        return;
    }
    // A change of the mesh or of the material asked for, a cleared one among them (back to the default), makes the
    // draw again.
    if (draw.mesh != mesh || draw.requested != material)
    {
        destroy_proxy(m_world, draw);
        draw.source.reset();
        draw.mesh = mesh;
        draw.requested = material;
        draw.material = material;
        draw.material_failed = false;
    }
    if (draw.material == nullptr && !draw.material_failed)
    {
        if (services->renderer == nullptr)
        {
            return;
        }
        standard_material_description description;
        description.instanced = true;
        description.tangents = mesh->format == assets::vertex_format::position_uv_normal_tangent;
        draw.material = acquire_standard_material(*services->renderer, description, services->assets);
        draw.material_failed = draw.material == nullptr;
    }
    if (draw.material == nullptr)
    {
        return;
    }
    const auto count = static_cast<std::uint32_t>(draw.transforms.size());
    if (draw.source == nullptr)
    {
        draw.source = rendering_engine::instanced_mesh::create(draw.material.get(), std::max(count, 1u));
        draw.source->set_geometry(draw.mesh);
    }
    draw.source->reserve_instances(count);
    draw.source->set_instance_transforms(0, draw.transforms);
    draw.source->set_instance_count(count);
    if (!draw.proxy.valid())
    {
        draw.proxy = m_world->create_mesh(in_render_space(draw.source->describe(), *m_world), core::math::mat4{1.0f});
        draw.described_revision = 0;
    }
    const std::uint64_t revision = draw.source->revision();
    if (revision != draw.described_revision)
    {
        m_world->set_mesh_source(draw.proxy, in_render_space(draw.source->describe(), *m_world));
        draw.source->write_instances(*m_world, draw.proxy);
        draw.described_revision = revision;
    }
}

void runtime::crowd_display_component::destroy_proxies()
{
    destroy_proxy(m_world, m_near);
    destroy_proxy(m_world, m_mid);
    destroy_proxy(m_world, m_impostor);
}

void runtime::crowd_display_component::destroy_proxy(rendering_engine::render_world* world, band_draw& draw)
{
    if (world != nullptr && draw.proxy.valid())
    {
        world->destroy_mesh(draw.proxy);
    }
    draw.proxy = {};
}

void runtime::crowd_display_component::set_near_sources(std::shared_ptr<const assets::animation_texture> texture,
                                                        std::shared_ptr<const rendering_engine::gltf_model> model,
                                                        std::string_view reference)
{
    m_given_texture = std::move(texture);
    m_given_model = std::move(model);
    m_given_reference = std::string{reference};
    // Made again from them at the next extraction.
    drop_animated();
}

const runtime::animated_instances_component* runtime::crowd_display_component::near_instances() const noexcept
{
    return m_animated.get();
}

std::optional<std::size_t> runtime::crowd_display_component::near_instance(crowd::agent_handle agent) const noexcept
{
    if (agent.slot >= m_slots.size() || m_slots[agent.slot].generation != agent.generation || agent.generation == 0 ||
        m_slots[agent.slot].copy == no_copy)
    {
        return std::nullopt;
    }
    return m_slots[agent.slot].copy;
}

bool runtime::crowd_display_component::sync_animated(node& owner)
{
    const bool given = m_given_texture != nullptr || m_given_model != nullptr;
    const bool wanted = given || (!near_model.empty() && !near_animation.empty());
    if (!wanted)
    {
        drop_animated();
        return false;
    }
    if (m_animated != nullptr && !given && (m_animated_model != near_model || m_animated_animation != near_animation))
    {
        drop_animated();
    }
    if (m_animated == nullptr)
    {
        m_animated = std::make_unique<animated_instances_component>();
        if (given)
        {
            m_animated->set_sources(m_given_texture, m_given_model, m_given_reference);
            m_animated_model.clear();
            m_animated_animation.clear();
        }
        else
        {
            m_animated->model = near_model;
            m_animated->animation = near_animation;
            m_animated_model = near_model;
            m_animated_animation = near_animation;
        }
        // The crowd's own promotion makes full characters of the nearest agents; the copies hand none over.
        m_animated->near_count = 0;
        m_animated->on_attach(owner);
        if (!m_active)
        {
            m_animated->on_active_changed(owner, false);
        }
        m_gaits_texture = nullptr;
    }
    return true;
}

void runtime::crowd_display_component::resolve_gaits()
{
    const assets::animation_texture* texture = m_animated->texture();
    if (texture == nullptr || (texture == m_gaits_texture && near_gaits == m_gaits_text))
    {
        return;
    }
    m_gaits_texture = texture;
    m_gaits_text = near_gaits;
    std::vector<std::pair<float, std::size_t>> found;
    for (const crowd::gait& gait : crowd::parse_gaits(near_gaits))
    {
        const std::size_t clip = m_animated->find_clip(gait.clip);
        if (clip == animated_instances_component::no_clip)
        {
            LOG_WRN("crowd display: the animation texture '%s' has no clip '%s' to walk with",
                    near_animation.empty() ? m_given_reference.c_str() : near_animation.c_str(),
                    gait.clip.c_str());
            continue;
        }
        const float speed = gait.speed.value_or(math::length(m_animated->clip_velocity(clip)));
        found.emplace_back(speed, clip);
    }
    // No gait named: the texture's first clip, standing; a texture of no clips has no gait, and the band draws its
    // mesh.
    if (found.empty() && !texture->clips.empty())
    {
        found.emplace_back(0.0f, std::size_t{0});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    m_gait_speeds.clear();
    m_gait_clips.clear();
    for (const auto& [speed, clip] : found)
    {
        m_gait_speeds.push_back(speed);
        m_gait_clips.push_back(clip);
    }
    // The way the fastest gait that travels carries a copy is the way it faces: turned onto +X, the way the
    // agent's heading points.
    m_turn = 0.0f;
    for (std::size_t index = found.size(); index-- > 0;)
    {
        const math::vec3 travel = m_animated->clip_velocity(m_gait_clips[index]);
        if (travel.x * travel.x + travel.y * travel.y > 1.0e-8f)
        {
            m_turn = -std::atan2(travel.y, travel.x);
            break;
        }
    }
    // Every copy takes its gait again from the new list.
    for (const std::uint32_t slot : m_copy_slots)
    {
        m_slots[slot].gait = no_copy;
    }
}

bool runtime::crowd_display_component::animate(std::uint32_t slot,
                                               const crowd::agent_view& agent,
                                               const math::dmat4& owner_inverse,
                                               const math::trs& owner_turn)
{
    slot_state& state = m_slots[slot];
    // Stood on the agent's feet and turned to its heading, in the node's space.
    math::trs placement;
    placement.translation = math::vec3{math::transform_point(owner_inverse, agent.position)};
    placement.rotation = owner_turn.rotation * math::quat_from_euler(math::vec3{0.0f, 0.0f, state.heading + m_turn});
    placement.scale = owner_turn.scale;
    const float speed = std::sqrt(agent.velocity.x * agent.velocity.x + agent.velocity.y * agent.velocity.y);
    const std::size_t gait = crowd::select_gait(speed, m_gait_speeds, state.gait);
    const float rate = crowd::gait_rate(speed, m_gait_speeds[gait]);
    const std::size_t clip = m_gait_clips[gait];
    // A time of the agent's own within its clip, so neighbours do not step together.
    const float duration = m_animated->texture()->clips[clip].duration;
    const float offset = duration * std::fmod(static_cast<float>(slot) * 0.6180340f, 1.0f);
    if (state.copy == no_copy)
    {
        const std::size_t copy = m_animated->add_instance(placement, clip, rate, offset);
        if (copy == animated_instances_component::no_instance)
        {
            return false;
        }
        state.copy = copy;
        m_copy_slots.push_back(slot);
        state.gait = gait;
        state.rate = rate;
    }
    else
    {
        m_animated->set_instance_placement(state.copy, placement);
        // The rate moves with the agent's speed; a small change is kept off, so a copy at a steady pace is not
        // written again.
        if (std::fabs(rate - state.rate) > 0.02f * state.rate)
        {
            m_animated->set_instance_speed(state.copy, rate);
            state.rate = rate;
        }
        if (gait != state.gait)
        {
            m_animated->play_instance(state.copy, clip, state.gait == no_copy ? 0.0f : near_fade, offset);
            state.gait = gait;
        }
    }
    state.seen = m_frame;
    return true;
}

void runtime::crowd_display_component::remove_copy(std::uint32_t slot)
{
    if (slot >= m_slots.size() || m_slots[slot].copy == no_copy)
    {
        return;
    }
    const std::size_t index = m_slots[slot].copy;
    m_slots[slot].copy = no_copy;
    m_slots[slot].gait = no_copy;
    if (m_animated != nullptr)
    {
        m_animated->remove_instance(index);
    }
    // The last copy takes the freed index, as the animated instances do.
    const std::uint32_t moved = m_copy_slots.back();
    m_copy_slots[index] = moved;
    m_copy_slots.pop_back();
    if (moved != slot)
    {
        m_slots[moved].copy = index;
    }
}

void runtime::crowd_display_component::drop_animated()
{
    if (m_animated != nullptr)
    {
        m_animated->on_destroy();
        m_animated.reset();
    }
    for (const std::uint32_t slot : m_copy_slots)
    {
        m_slots[slot].copy = no_copy;
        m_slots[slot].gait = no_copy;
    }
    m_copy_slots.clear();
    m_gaits_texture = nullptr;
}
