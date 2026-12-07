// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/components/audio_event_component.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <core/log.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>

namespace
{
    // Whether a play without a middleware has been reported this run.
    std::atomic<bool> g_reported_missing_middleware{false};

    std::string_view trimmed(std::string_view text)
    {
        const std::size_t first = text.find_first_not_of(" \t");
        if (first == std::string_view::npos)
        {
            return {};
        }
        const std::size_t last = text.find_last_not_of(" \t");
        return text.substr(first, last - first + 1);
    }
} // namespace

std::vector<runtime::audio_event_parameter> runtime::parse_audio_event_parameters(std::string_view text)
{
    std::vector<audio_event_parameter> parameters;
    while (!text.empty())
    {
        const std::size_t comma = text.find(',');
        const std::string_view pair = trimmed(text.substr(0, comma));
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        if (pair.empty())
        {
            continue;
        }
        const std::size_t equals = pair.find('=');
        const std::string_view name = trimmed(pair.substr(0, equals));
        const std::string value_text{equals == std::string_view::npos ? std::string_view{}
                                                                      : trimmed(pair.substr(equals + 1))};
        char* end = nullptr;
        const float value = std::strtof(value_text.c_str(), &end);
        if (name.empty() || value_text.empty() || end != value_text.c_str() + value_text.size())
        {
            LOG_WRN("audio_event: skipping the parameter '%.*s', which is not name=number",
                    static_cast<int>(pair.size()),
                    pair.data());
            continue;
        }
        parameters.push_back(audio_event_parameter{std::string{name}, value});
    }
    return parameters;
}

std::string runtime::format_audio_event_parameters(const std::vector<audio_event_parameter>& parameters)
{
    std::string text;
    for (const audio_event_parameter& parameter : parameters)
    {
        if (!text.empty())
        {
            text += ", ";
        }
        char value[32];
        std::snprintf(value, sizeof(value), "%.9g", static_cast<double>(parameter.value));
        text += parameter.name;
        text += '=';
        text += value;
    }
    return text;
}

runtime::audio_event_component::audio_event_component(config cfg) : m_config(std::move(cfg)) {}

void runtime::audio_event_component::on_attach(node& owner)
{
    const engine_services* services = services_of(owner);
    m_middleware = services != nullptr ? services->audio_middleware : nullptr;
    m_attributes = audio_attributes_of(owner.world_matrix(), core::math::vec3{0.0f, 0.0f, 0.0f});
    m_attached = true;
    if (m_config.play_on_attach)
    {
        play();
    }
}

void runtime::audio_event_component::sync(node& owner, double delta_seconds)
{
    const core::math::vec3 previous = m_attributes.position;
    const core::math::mat4 world = owner.world_matrix();
    const core::math::vec3 position{world.m[12], world.m[13], world.m[14]};
    const core::math::vec3 velocity =
        delta_seconds > 0.0 ? (position - previous) / static_cast<float>(delta_seconds) : core::math::vec3{};
    m_attributes = audio_attributes_of(world, velocity);
    if (m_middleware != nullptr && m_instance != 0 && m_config.spatial)
    {
        m_middleware->set_event_3d_attributes(m_instance, m_attributes);
    }
}

void runtime::audio_event_component::on_destroy()
{
    if (m_middleware != nullptr && m_instance != 0)
    {
        m_middleware->release_event(m_instance);
    }
    m_instance = 0;
    m_middleware = nullptr;
    m_attached = false;
}

void runtime::audio_event_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_middleware != nullptr && m_instance != 0)
    {
        m_middleware->set_event_paused(m_instance, !active);
    }
}

bool runtime::audio_event_component::ensure_instance()
{
    if (m_middleware == nullptr)
    {
        if (m_attached && !g_reported_missing_middleware.exchange(true))
        {
            LOG_WRN("audio_event: no audio middleware is running (audio_middleware.name), so '%s' and every other "
                    "audio event plays nothing",
                    m_config.event.c_str());
        }
        return false;
    }
    if (m_instance != 0)
    {
        return true;
    }
    m_instance = m_middleware->create_event(m_config.event);
    if (m_instance == 0)
    {
        return false;
    }
    m_middleware->set_event_volume(m_instance, m_config.volume);
    for (const audio_event_parameter& parameter : m_config.parameters)
    {
        m_middleware->set_event_parameter(m_instance, parameter.name, parameter.value);
    }
    if (m_config.spatial)
    {
        m_middleware->set_event_3d_attributes(m_instance, m_attributes);
    }
    return true;
}

void runtime::audio_event_component::play()
{
    if (m_config.event.empty() || !ensure_instance())
    {
        return;
    }
    m_middleware->start_event(m_instance);
}

void runtime::audio_event_component::stop()
{
    if (m_middleware != nullptr && m_instance != 0)
    {
        m_middleware->stop_event(m_instance, m_config.allow_fadeout);
    }
}

bool runtime::audio_event_component::is_playing() const
{
    return m_middleware != nullptr && m_instance != 0 && m_middleware->is_event_playing(m_instance);
}

void runtime::audio_event_component::set_event(std::string event)
{
    if (event == m_config.event)
    {
        return;
    }
    if (m_middleware != nullptr && m_instance != 0)
    {
        m_middleware->release_event(m_instance);
    }
    m_instance = 0;
    m_config.event = std::move(event);
}

void runtime::audio_event_component::set_volume(float volume)
{
    m_config.volume = volume;
    if (m_middleware != nullptr && m_instance != 0)
    {
        m_middleware->set_event_volume(m_instance, volume);
    }
}

void runtime::audio_event_component::set_parameter(std::string_view name, float value)
{
    const auto held = std::find_if(m_config.parameters.begin(),
                                   m_config.parameters.end(),
                                   [name](const audio_event_parameter& parameter) { return parameter.name == name; });
    if (held != m_config.parameters.end())
    {
        held->value = value;
    }
    else
    {
        m_config.parameters.push_back(audio_event_parameter{std::string{name}, value});
    }
    if (m_middleware != nullptr && m_instance != 0)
    {
        m_middleware->set_event_parameter(m_instance, name, value);
    }
}

std::optional<float> runtime::audio_event_component::parameter(std::string_view name) const
{
    for (const audio_event_parameter& parameter : m_config.parameters)
    {
        if (parameter.name == name)
        {
            return parameter.value;
        }
    }
    return std::nullopt;
}

void runtime::audio_event_component::set_parameters(std::vector<audio_event_parameter> parameters)
{
    m_config.parameters = std::move(parameters);
    if (m_middleware != nullptr && m_instance != 0)
    {
        for (const audio_event_parameter& parameter : m_config.parameters)
        {
            m_middleware->set_event_parameter(m_instance, parameter.name, parameter.value);
        }
    }
}
