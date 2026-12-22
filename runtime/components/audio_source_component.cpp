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
#include <core/audio/audio_graph_voice.hpp>
#include <core/log.hpp>
#include <core/math/constants.hpp>
#include <core/math/dmat4.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/sound_player.hpp>
#include <runtime/wind.hpp>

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

    // The node's forward axis (+X) in the world, of unit length; +X for a degenerate matrix.
    core::math::vec3 forward_of(const runtime::node& owner)
    {
        const core::math::dmat4 world = owner.world_matrix();
        const core::math::vec3 axis{
            static_cast<float>(world.m[0]), static_cast<float>(world.m[1]), static_cast<float>(world.m[2])};
        const float length = core::math::length(axis);
        return length > 1.0e-6f ? axis / length : core::math::vec3{1.0f, 0.0f, 0.0f};
    }
} // namespace

runtime::audio_source_component::audio_source_component(config cfg) : m_config{std::move(cfg)} {}

void runtime::audio_source_component::on_attach(node& owner)
{
    const engine_services* services = services_of(owner);
    m_audio = services != nullptr ? services->audio : nullptr;
    m_sounds = services != nullptr ? services->sounds : nullptr;
    m_position = owner.world_position();
    m_direction = forward_of(owner);
    m_velocity.measure(m_position, 0.0);
    m_wind = services != nullptr ? services->wind : nullptr;
    follow_wind();
    if (m_config.play_on_attach)
    {
        play();
    }
}

void runtime::audio_source_component::sync(node& owner, double delta_seconds)
{
    m_position = owner.world_position();
    m_direction = forward_of(owner);
    const core::math::vec3 velocity = m_velocity.measure(m_position, delta_seconds);
    // A propagated source keeps playing from where the propagation put it until its next update.
    const core::math::dvec3& heard = m_propagated ? m_propagated_position : m_position;
    if (m_config.spatial && m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_position(m_voice, audio->local_position(heard));
            audio->set_motion(m_voice, velocity, m_direction);
        }
    }
    if (m_config.spatial && m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_position(m_instance, heard);
        m_sounds->set_motion(m_instance, velocity, m_direction);
    }
    follow_wind();
}

void runtime::audio_source_component::follow_wind()
{
    if (!(m_config.wind_gain > 0.0f) && m_config.wind_parameter.empty())
    {
        m_wind_level = 0.0f;
        return;
    }
    const float level = m_wind != nullptr ? m_wind->level(m_position) : 0.0f;
    if (m_wind_posted && level == m_wind_level)
    {
        return;
    }
    m_wind_level = level;
    m_wind_posted = true;
    if (m_config.wind_gain > 0.0f)
    {
        post_gain();
    }
    if (!m_config.wind_parameter.empty())
    {
        set_parameter(m_config.wind_parameter, level);
    }
}

float runtime::audio_source_component::played_gain() const noexcept
{
    if (!(m_config.wind_gain > 0.0f))
    {
        return m_config.gain;
    }
    const float share = std::min(m_config.wind_gain, 1.0f);
    return m_config.gain * (1.0f - share + share * m_wind_level);
}

void runtime::audio_source_component::set_wind_gain(float share)
{
    m_config.wind_gain = share;
    m_wind_posted = false;
    post_gain();
}

void runtime::audio_source_component::set_wind_parameter(std::string name)
{
    m_config.wind_parameter = std::move(name);
    m_wind_posted = false;
}

core::audio_spatial_shape runtime::audio_source_component::spatial_shape() const
{
    constexpr float k_radians = core::math::pi / 180.0f;
    core::audio_spatial_shape shape;
    shape.doppler = m_config.doppler;
    shape.cone.inner_angle = m_config.cone_inner_angle * k_radians;
    shape.cone.outer_angle = m_config.cone_outer_angle * k_radians;
    shape.cone.outer_gain = m_config.cone_outer_gain;
    shape.cone.outer_cutoff = m_config.cone_outer_cutoff;
    shape.spread = m_config.spread;
    shape.air.cutoff = m_config.air_absorption_cutoff;
    shape.air.curve.min_distance = 0.0f;
    shape.air.curve.max_distance = std::max(m_config.air_absorption_distance, 0.001f);
    return shape;
}

void runtime::audio_source_component::post_shape()
{
    if (m_voice.valid() && m_audio != nullptr)
    {
        m_audio->set_shape(m_voice, spatial_shape());
    }
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_shape(m_instance, spatial_shape());
    }
}

void runtime::audio_source_component::set_doppler(float factor)
{
    m_config.doppler = factor;
    post_shape();
}

void runtime::audio_source_component::set_cone(float inner_degrees,
                                               float outer_degrees,
                                               float outer_gain,
                                               float outer_cutoff)
{
    m_config.cone_inner_angle = inner_degrees;
    m_config.cone_outer_angle = outer_degrees;
    m_config.cone_outer_gain = outer_gain;
    m_config.cone_outer_cutoff = outer_cutoff;
    post_shape();
}

void runtime::audio_source_component::set_spread(float radius)
{
    m_config.spread = radius;
    post_shape();
}

void runtime::audio_source_component::set_air_absorption(float cutoff, float distance)
{
    m_config.air_absorption_cutoff = cutoff;
    m_config.air_absorption_distance = distance;
    post_shape();
}

float runtime::audio_source_component::doppler_rate() const
{
    if (m_voice.valid() && m_audio != nullptr)
    {
        return m_audio->doppler_rate(m_voice);
    }
    if (m_instance.valid() && m_sounds != nullptr)
    {
        return m_sounds->doppler_rate(m_instance);
    }
    return 1.0f;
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
    if (m_config.graph != nullptr)
    {
        core::audio* audio = m_audio;
        if (audio == nullptr || m_sounds == nullptr)
        {
            return;
        }
        stop();
        core::audio_play_params params = play_params(*audio);
        params.clip = nullptr;
        params.graph = m_sounds->instantiate_graph(m_config.graph);
        // It starts with the parameters set on the source.
        for (const auto& [name, value] : m_controls.parameters)
        {
            if (const int index = m_config.graph->parameter_index(name); index >= 0)
            {
                params.graph->set_parameter(static_cast<std::size_t>(index), value);
            }
        }
        m_voice = audio->play(params);
        m_posted_occlusion = -1.0f;
        return;
    }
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
    if (m_config.graph != nullptr && m_voice.valid() && m_audio != nullptr)
    {
        if (const int index = m_config.graph->parameter_index(name); index >= 0)
        {
            m_audio->set_graph_parameter(m_voice, static_cast<std::size_t>(index), value);
        }
    }
}

void runtime::audio_source_component::trigger(const std::string& name)
{
    if (m_config.graph != nullptr && m_voice.valid() && m_audio != nullptr)
    {
        if (const int index = m_config.graph->trigger_index(name); index >= 0)
        {
            m_audio->fire_graph_trigger(m_voice, static_cast<std::size_t>(index));
        }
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
    params.gain = played_gain();
    params.pitch = m_config.pitch;
    params.loop = m_config.loop;
    params.pan = m_config.pan;
    params.lfe_send = m_config.lfe_send;
    params.spatial = m_config.spatial;
    params.position = audio.local_position(m_position);
    params.velocity = m_velocity.velocity();
    params.direction = m_direction;
    params.shape = spatial_shape();
    params.min_distance = m_config.min_distance;
    params.max_distance = m_config.max_distance;
    params.rolloff = m_config.rolloff;
    params.curve = m_config.curve;
    params.curve_points = m_config.curve_points;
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
    post_gain();
}

void runtime::audio_source_component::post_gain()
{
    const float gain = played_gain();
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

void runtime::audio_source_component::set_lfe_send(float send)
{
    m_config.lfe_send = send;
    if (m_instance.valid() && m_sounds != nullptr)
    {
        for (const core::audio_voice_id voice : m_sounds->voices(m_instance))
        {
            if (core::audio* audio = m_audio)
            {
                audio->set_lfe_send(voice, send);
            }
        }
    }
    if (m_voice.valid())
    {
        if (core::audio* audio = m_audio)
        {
            audio->set_lfe_send(m_voice, send);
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

void runtime::audio_source_component::set_propagation(
    const core::math::dvec3& position, float gain, float cutoff, const core::math::dvec3& apparent, float weight)
{
    m_propagated = true;
    m_propagated_position = position;
    m_apparent = apparent;
    m_propagation_weight = weight;
    core::audio* audio = m_audio;
    if (audio == nullptr)
    {
        return;
    }
    // The occlusion hands the voice its shaping again once the propagation lets go.
    m_posted_occlusion = -1.0f;
    if (m_voice.valid())
    {
        audio->set_position(m_voice, audio->local_position(position));
        audio->set_occlusion(m_voice, gain, cutoff);
    }
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_position(m_instance, position);
        for (const core::audio_voice_id voice : m_sounds->voices(m_instance))
        {
            audio->set_occlusion(voice, gain, cutoff);
        }
    }
}

void runtime::audio_source_component::clear_propagation()
{
    if (!m_propagated)
    {
        return;
    }
    m_propagated = false;
    m_propagation_weight = 0.0f;
    m_posted_occlusion = -1.0f;
    core::audio* audio = m_audio;
    if (audio == nullptr || !m_config.spatial)
    {
        return;
    }
    if (m_voice.valid())
    {
        audio->set_position(m_voice, audio->local_position(m_position));
    }
    if (m_instance.valid() && m_sounds != nullptr)
    {
        m_sounds->set_position(m_instance, m_position);
    }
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
    // The propagation shapes a propagated source in place of the occlusion.
    if (m_audio == nullptr || m_propagated)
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
