// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/audio_listener_component.hpp>

#include <cstddef>

#include <core/audio/audio.hpp>
#include <core/math/math.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    // A +Y column shorter than this carries no direction (a zero-scale
    // node); fall back to the unrotated convention rather than divide by ~0.
    constexpr float degenerate_length = 1e-6f;

    // World-space right axis of a node's world matrix: the engine's right is
    // -Y given +X forward and +Z up (core::math::world_right; see also
    // core::transform::get_right(), which applies the same convention to the
    // local/parent frame), so this negates the world matrix's +Y column
    // rather than reading get_right(), which is only correct in the parent's
    // frame — a nested, rotated parent would otherwise skew the pan axis.
    // Guarded exactly like light_component guards its forward column.
    core::math::vec3 world_right_axis(const core::math::mat4& world)
    {
        const core::math::vec3 y_axis{world.m[4], world.m[5], world.m[6]};
        const float len = core::math::length(y_axis);
        return len > degenerate_length ? (y_axis / -len) : core::math::world_right;
    }

    // World-space up axis of a node's world matrix, its +Z column, which the
    // head model tells above from below by (core::audio_spatialization::hrtf).
    core::math::vec3 world_up_axis(const core::math::mat4& world)
    {
        const core::math::vec3 z_axis{world.m[8], world.m[9], world.m[10]};
        const float len = core::math::length(z_axis);
        return len > degenerate_length ? (z_axis / len) : core::math::world_up;
    }

    void push_transform(core::audio& audio, core::audio::listener_token token, const runtime::node& owner)
    {
        const core::math::mat4 world = owner.world_matrix();
        audio.set_listener_transform(
            token, audio.local_position(owner.world_position()), world_right_axis(world), world_up_axis(world));
    }
} // namespace

void runtime::audio_listener_component::on_attach(node& owner)
{
    const engine_services* services = services_of(owner);
    m_audio = services != nullptr ? services->audio : nullptr;
    if (m_audio == nullptr)
    {
        return;
    }
    m_token = m_audio->attach_listener();
    push_transform(*m_audio, m_token, owner);
    m_audio->set_listener_velocity(m_token, m_motion.measure(owner.world_position(), 0.0));
}

void runtime::audio_listener_component::sync(node& owner, double real_delta_seconds)
{
    if (m_token == 0)
    {
        return;
    }
    if (core::audio* audio = m_audio)
    {
        push_transform(*audio, m_token, owner);
        audio->set_listener_velocity(m_token, m_motion.measure(owner.world_position(), real_delta_seconds));
    }
}

void runtime::audio_listener_component::on_destroy()
{
    if (m_token == 0)
    {
        return;
    }
    if (core::audio* audio = m_audio)
    {
        audio->detach_listener(m_token);
    }
    m_token = 0;
}

void runtime::audio_listener_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_token == 0)
    {
        return;
    }
    if (core::audio* audio = m_audio)
    {
        audio->set_listener_enabled(m_token, active);
    }
}

void runtime::sync_audio_poses(scene_manager& scenes, core::audio& mixer, double real_delta_seconds)
{
    if (const node* listener = active_listener_node(scenes, mixer); listener != nullptr)
    {
        mixer.set_origin(listener->world_position());
    }
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scenes.scene_at(index).each_visited<audio_listener_component>(
            [real_delta_seconds](node& owner, audio_listener_component& listener)
            { listener.sync(owner, real_delta_seconds); });
    }
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scenes.scene_at(index).each_visited<audio_source_component>(
            [real_delta_seconds](node& owner, audio_source_component& source)
            { source.sync(owner, real_delta_seconds); });
    }
}
