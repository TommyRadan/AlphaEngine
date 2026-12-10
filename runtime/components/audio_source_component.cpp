// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/components/audio_source_component.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/sound_player.hpp>

namespace
{
    // The bus @p name names in @p audio, or the master bus (logged).
    core::audio_bus_id bus_of(const core::audio& audio, const std::string& name)
    {
        const core::audio_bus_id bus = audio.find_bus(name);
        if (bus == core::audio_buses::none)
        {
            LOG_WRN("runtime::audio_source_component: no mixer bus '%s'; it plays into the master bus", name.c_str());
            return core::audio_buses::master;
        }
        return bus;
    }

    // The node's forward axis (+X) in the world, of unit length; +X for a node scaled to nothing.
    core::math::vec3 forward_axis(const runtime::node& owner)
    {
        const core::math::mat4 world = owner.world_matrix();
        const core::math::vec3 axis{world.m[0], world.m[1], world.m[2]};
        const float length = core::math::length(axis);
        return length > 1e-6f ? axis / length : core::math::world_forward;
    }
} // namespace

runtime::audio_source_component::audio_source_component(config cfg) : m_config{std::move(cfg)} {}

void runtime::audio_source_component::on_attach(node& owner)
{
    const engine_services* services = services_of(owner);
    m_audio = services != nullptr ? services->audio : nullptr;
    m_sounds = services != nullptr ? services->sounds : nullptr;
    m_position = owner.world_position();
    m_forward = forward_axis(owner);
    m_motion.measure(m_position, 0.0);
    if (m_config.play_on_attach)
    {
        play();
    }
}

void runtime::audio_source_component::sync(node& owner, double real_delta_seconds)
{
    m_position = owner.world_position();
    m_forward = forward_axis(owner);
    const core::math::vec3 velocity = m_motion.measure(m_position, real_delta_seconds);
    if (m_config.spatial && m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_position(m_voice, audio->local_position(m_position));
            audio->set_velocity(m_voice, velocity);
            audio->set_forward(m_voice, m_forward);
        }
    }
    if (m_config.spatial && m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_position(m_instance, m_position);
        m_sounds->set_motion(m_instance, velocity, m_forward);
    }
}

void runtime::audio_source_component::set_emitter(const core::audio_emitter& emitter)
{
    m_config.emitter = core::sanitize(emitter);
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_emitter(m_instance, m_config.emitter);
    }
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_emitter(m_voice, m_config.emitter);
        }
    }
}

float runtime::audio_source_component::doppler_rate() const
{
    const core::audio* audio = m_audio;
    if (audio == nullptr)
    {
        return 1.0f;
    }
    if (m_instance.valid() && m_sounds != nullptr)
    {
        const std::vector<core::audio_voice_id> voices = m_sounds->voices(m_instance);
        return voices.empty() ? 1.0f : audio->doppler_rate(voices.front());
    }
    return audio->doppler_rate(m_voice);
}

void runtime::audio_source_component::on_destroy()
{
    stop();
}

void runtime::audio_source_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_paused(m_instance, !active);
    }
    if (!m_voice.valid())
    {
        return;
    }
    if (core::audio* audio = m_audio)
    {
        audio->set_paused(m_voice, !active);
    }
}

void runtime::audio_source_component::play()
{
    if (m_config.sound != nullptr)
    {
        play_sound(m_config.sound);
        return;
    }
    if (m_config.clip == nullptr)
    {
        return;
    }
    core::audio* audio = m_audio;
    if (audio == nullptr)
    {
        return;
    }

    // Retriggering an already-playing source replaces its voice rather than
    // layering a second one.
    stop();
    m_voice = audio->play(play_params(*audio));
    // A new voice starts open: hand it the occlusion again.
    m_posted_occlusion = -1.0f;
}

void runtime::audio_source_component::play_sound(const std::shared_ptr<const assets::sound_container>& sound)
{
    core::audio* audio = m_audio;
    if (sound == nullptr || audio == nullptr || m_sounds == nullptr)
    {
        return;
    }
    stop();
    m_instance = m_sounds->play(sound, play_params(*audio), m_controls);
    m_posted_occlusion = -1.0f;
}

void runtime::audio_source_component::set_parameter(const std::string& name, float value)
{
    m_controls.parameters[name] = value;
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_parameter(m_instance, name, value);
    }
}

float runtime::audio_source_component::parameter(const std::string& name) const
{
    const auto found = m_controls.parameters.find(name);
    return found != m_controls.parameters.end() ? found->second : 0.0f;
}

void runtime::audio_source_component::set_switch(const std::string& name, const std::string& value)
{
    m_controls.switches[name] = value;
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_switch(m_instance, name, value);
    }
}

core::audio_play_params runtime::audio_source_component::play_params(const core::audio& audio) const
{
    core::audio_play_params params;
    params.clip = m_config.clip;
    params.gain = m_config.gain;
    params.pitch = m_config.pitch;
    params.loop = m_config.loop;
    params.pan = m_config.pan;
    params.spatial = m_config.spatial;
    params.position = audio.local_position(m_position);
    params.min_distance = m_config.min_distance;
    params.max_distance = m_config.max_distance;
    params.rolloff = m_config.rolloff;
    params.curve = m_config.curve;
    params.curve_points = m_config.curve_points;
    params.velocity = m_motion.velocity();
    params.forward = m_forward;
    params.emitter = m_config.emitter;
    params.bus = bus_of(audio, m_config.bus);
    params.priority = m_config.priority;
    if (!m_config.concurrency.empty())
    {
        params.concurrency = audio.find_concurrency(m_config.concurrency);
        if (params.concurrency == 0)
        {
            LOG_WRN("runtime::audio_source_component: no concurrency group '%s'; it plays in none",
                    m_config.concurrency.c_str());
        }
    }
    return params;
}

void runtime::audio_source_component::set_bus(std::string bus)
{
    m_config.bus = std::move(bus);
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_bus(m_voice, bus_of(*audio, m_config.bus));
        }
    }
}

void runtime::audio_source_component::set_priority(std::uint8_t priority)
{
    m_config.priority = priority;
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_priority(m_voice, priority);
        }
    }
}

bool runtime::audio_source_component::is_virtual() const
{
    const core::audio* audio = m_audio;
    return audio != nullptr && m_voice.valid() && audio->is_virtual(m_voice);
}

void runtime::audio_source_component::stop()
{
    if (m_instance.valid())
    {
        if (m_sounds != nullptr)
        {
            m_sounds->stop(m_instance);
        }
        m_instance = sound_instance_id{};
    }
    if (!m_voice.valid())
    {
        return;
    }
    if (core::audio* audio = m_audio)
    {
        audio->stop(m_voice);
    }
    m_voice = core::audio_voice_id{};
}

bool runtime::audio_source_component::is_playing() const
{
    if (m_instance.valid())
    {
        return m_sounds != nullptr && m_sounds->is_playing(m_instance);
    }
    if (!m_voice.valid())
    {
        return false;
    }
    core::audio* audio = m_audio;
    return audio != nullptr && audio->is_playing(m_voice);
}

void runtime::audio_source_component::set_gain(float gain)
{
    m_config.gain = gain;
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_gain(m_instance, gain);
    }
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_gain(m_voice, gain);
        }
    }
}

void runtime::audio_source_component::set_pitch(float pitch)
{
    m_config.pitch = pitch;
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_pitch(m_voice, pitch);
        }
    }
}

void runtime::audio_source_component::set_pan(float pan)
{
    m_config.pan = pan;
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_pan(m_voice, pan);
        }
    }
}

void runtime::audio_source_component::set_attenuation(float min_distance, float max_distance, float rolloff)
{
    m_config.min_distance = min_distance;
    m_config.max_distance = max_distance;
    m_config.rolloff = rolloff;
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_attenuation(m_voice, attenuation());
        }
    }
}

void runtime::audio_source_component::set_distance_curve(core::audio_distance_curve curve,
                                                         std::vector<core::audio_curve_point> points)
{
    if (points.size() > core::k_max_audio_curve_points)
    {
        points.resize(core::k_max_audio_curve_points);
    }
    m_config.curve = curve;
    m_config.curve_points = std::move(points);
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_attenuation(m_voice, attenuation());
        }
    }
}

core::audio_attenuation runtime::audio_source_component::attenuation() const
{
    core::audio_attenuation result;
    result.curve = m_config.curve;
    result.min_distance = m_config.min_distance;
    result.max_distance = m_config.max_distance;
    result.rolloff = m_config.rolloff;
    result.point_count =
        static_cast<std::uint32_t>(std::min(m_config.curve_points.size(), core::k_max_audio_curve_points));
    std::copy_n(m_config.curve_points.begin(), result.point_count, result.points.begin());
    return core::sanitize(result);
}

runtime::occlusion_shaping runtime::shape_occlusion(float amount, float gain_db, float cutoff) noexcept
{
    const float share = std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f;
    occlusion_shaping shaping;
    shaping.gain = std::pow(10.0f, std::min(gain_db, 0.0f) * share / 20.0f);
    const float open = core::audio::k_open_cutoff;
    const float closed = std::clamp(cutoff, 10.0f, open);
    shaping.cutoff = std::exp(std::log(open) + (std::log(closed) - std::log(open)) * share);
    return shaping;
}

void runtime::audio_source_component::set_occlusion(
    bool enabled, float gain_db, float cutoff, float radius, std::uint32_t layers, float ease_seconds) noexcept
{
    m_config.occlusion = enabled;
    m_config.occlusion_gain_db = gain_db;
    m_config.occlusion_cutoff = cutoff;
    m_config.occlusion_radius = radius;
    m_config.occlusion_layers = layers;
    m_config.occlusion_time = ease_seconds;
}

void runtime::audio_source_component::apply_occlusion(float target, float delta_seconds)
{
    const float goal = m_config.occlusion && std::isfinite(target) ? std::clamp(target, 0.0f, 1.0f) : 0.0f;
    const float time = m_config.occlusion_time;
    const float step =
        time > 0.0f && std::isfinite(delta_seconds) ? 1.0f - std::exp(-std::max(delta_seconds, 0.0f) / time) : 1.0f;
    m_occlusion += (goal - m_occlusion) * step;
    // Close enough to where it is heading, it lands there, so an open source ends exactly open.
    if (std::abs(goal - m_occlusion) < 1e-3f)
    {
        m_occlusion = goal;
    }
    if (m_audio == nullptr)
    {
        return;
    }
    const occlusion_shaping shaping =
        shape_occlusion(m_occlusion, m_config.occlusion_gain_db, m_config.occlusion_cutoff);
    // A sound's instance starts voices as it plays, each open, so all of
    // them are handed the occlusion every frame.
    if (m_instance.valid() && m_sounds != nullptr)
    {
        for (const core::audio_voice_id voice : m_sounds->voices(m_instance))
        {
            m_audio->set_occlusion(voice, shaping.gain, shaping.cutoff);
        }
        return;
    }
    if (!m_voice.valid() || std::abs(m_occlusion - m_posted_occlusion) < 1e-4f)
    {
        return;
    }
    m_audio->set_occlusion(m_voice, shaping.gain, shaping.cutoff);
    m_posted_occlusion = m_occlusion;
}
