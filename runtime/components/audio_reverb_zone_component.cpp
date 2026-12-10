// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/components/audio_reverb_zone_component.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;

    // A change of a reverb setting smaller than this is not handed to the mix.
    constexpr float k_setting_tolerance = 1e-4f;

    bool same(const runtime::reverb_settings& a, const runtime::reverb_settings& b) noexcept
    {
        return std::abs(a.room_size - b.room_size) < k_setting_tolerance &&
               std::abs(a.damping - b.damping) < k_setting_tolerance && std::abs(a.mix - b.mix) < k_setting_tolerance;
    }

    core::audio_effect_params reverb_params(const runtime::reverb_settings& settings) noexcept
    {
        core::audio_effect_params params;
        params.type = core::audio_effect_type::reverb;
        params.room_size = settings.room_size;
        params.damping = settings.damping;
        params.mix = settings.mix;
        return params;
    }

    math::vec3 transform_point(const math::mat4& matrix, const math::vec3& point) noexcept
    {
        const math::vec4 result = matrix * math::vec4{point, 1.0f};
        return math::vec3{result.x, result.y, result.z};
    }
} // namespace

runtime::reverb_settings runtime::reverb_preset_settings(reverb_preset preset) noexcept
{
    switch (preset)
    {
    case reverb_preset::room:
        return {0.3f, 0.6f, 0.2f};
    case reverb_preset::hall:
        return {0.8f, 0.3f, 0.3f};
    case reverb_preset::cave:
        return {0.9f, 0.7f, 0.45f};
    case reverb_preset::arena:
        return {0.95f, 0.2f, 0.35f};
    case reverb_preset::bathroom:
        return {0.25f, 0.1f, 0.4f};
    case reverb_preset::custom:
        break;
    }
    return {};
}

runtime::reverb_settings runtime::blend_reverb(std::span<const weighted_reverb> zones) noexcept
{
    float total = 0.0f;
    reverb_settings sum{0.0f, 0.0f, 0.0f};
    for (const weighted_reverb& zone : zones)
    {
        const float weight = std::isfinite(zone.weight) ? std::clamp(zone.weight, 0.0f, 1.0f) : 0.0f;
        total += weight;
        sum.room_size += zone.settings.room_size * weight;
        sum.damping += zone.settings.damping * weight;
        sum.mix += zone.settings.mix * weight;
    }
    if (!(total > 0.0f))
    {
        reverb_settings dry;
        dry.mix = 0.0f;
        return dry;
    }
    // The settings are the zones' average; while the zones count for less than one in all, the listener is
    // partly outside them, and the reverb fades out with the total.
    return {sum.room_size / total, sum.damping / total, sum.mix / total * std::min(total, 1.0f)};
}

runtime::reverb_settings runtime::audio_reverb_zone_component::settings() const noexcept
{
    return m_config.preset == reverb_preset::custom ? m_config.custom : reverb_preset_settings(m_config.preset);
}

float runtime::audio_reverb_zone_component::weight(const math::mat4& world, const math::vec3& listener) const noexcept
{
    // The point of the volume nearest the listener, found in the node's space and measured in the world's, so a
    // scaled or turned node gives its zone the size and blend it shows.
    const math::vec3 local = transform_point(math::inverse(world), listener);
    math::vec3 nearest = local;
    if (m_config.shape == reverb_zone_shape::box)
    {
        const math::vec3 half{
            std::abs(m_config.half_extents.x), std::abs(m_config.half_extents.y), std::abs(m_config.half_extents.z)};
        nearest = math::vec3{std::clamp(local.x, -half.x, half.x),
                             std::clamp(local.y, -half.y, half.y),
                             std::clamp(local.z, -half.z, half.z)};
    }
    else
    {
        const float radius = std::abs(m_config.radius);
        const float length = math::length(local);
        if (length > radius)
        {
            nearest = local * (radius / length);
        }
    }
    const float outside = math::length(listener - transform_point(world, nearest));
    if (!(outside > 0.0f))
    {
        return 1.0f;
    }
    const float blend = m_config.blend_distance;
    if (!(blend > 0.0f))
    {
        return 0.0f;
    }
    return std::clamp(1.0f - outside / blend, 0.0f, 1.0f);
}

const runtime::node* runtime::active_listener_node(scene_manager& scenes, const core::audio& mixer)
{
    const std::uint32_t active = mixer.active_listener_token();
    const node* listener = nullptr;
    if (active == 0)
    {
        return listener;
    }
    for (std::size_t index = 0; index < scenes.scene_count() && listener == nullptr; ++index)
    {
        scenes.scene_at(index).each_visited<audio_listener_component>(
            [&listener, active](node& owner, audio_listener_component& component)
            {
                if (component.token() == active)
                {
                    listener = &owner;
                }
            });
    }
    return listener;
}

struct runtime::reverb_zone_mixer::state
{
    // A bus's reverb: the effect, and the settings last handed to it.
    struct bus_reverb
    {
        core::audio_effect_id effect{0};
        reverb_settings settings{};
    };
    std::map<core::audio_bus_id, bus_reverb> buses;
    // The zones weighed this frame, by the bus they drive.
    std::map<core::audio_bus_id, std::vector<weighted_reverb>> zones;
    std::vector<std::string> warned_buses;
};

runtime::reverb_zone_mixer::reverb_zone_mixer() : m_state{std::make_unique<state>()} {}

runtime::reverb_zone_mixer::~reverb_zone_mixer() = default;

void runtime::reverb_zone_mixer::update(scene_manager& scenes, core::audio& mixer)
{
    state& self = *m_state;
    const node* listener = active_listener_node(scenes, mixer);
    // Each zone is measured in a frame about the listener, so its weight keeps
    // its precision far from the world's origin.
    const math::dvec3 position = listener != nullptr ? listener->world_position() : math::dvec3{};

    for (auto& [bus, zones] : self.zones)
    {
        zones.clear();
    }
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scenes.scene_at(index).each_visited<audio_reverb_zone_component>(
            [&](node& owner, audio_reverb_zone_component& zone)
            {
                const std::string& name = zone.configuration().bus;
                const core::audio_bus_id bus = mixer.find_bus(name);
                if (bus == core::audio_buses::none)
                {
                    if (std::find(self.warned_buses.begin(), self.warned_buses.end(), name) == self.warned_buses.end())
                    {
                        LOG_WRN("audio reverb zone '%s': no mixer bus '%s'; the zone is skipped",
                                owner.name().c_str(),
                                name.c_str());
                        self.warned_buses.push_back(name);
                    }
                    return;
                }
                const float weight = listener != nullptr
                                         ? zone.weight(math::relative_to(owner.world_matrix(), position), math::vec3{})
                                         : 0.0f;
                self.zones[bus].push_back({zone.settings(), weight});
            });
    }

    for (auto it = self.zones.begin(); it != self.zones.end();)
    {
        const core::audio_bus_id bus = it->first;
        if (it->second.empty())
        {
            // No zone drives the bus any more: its reverb comes off.
            if (const auto found = self.buses.find(bus); found != self.buses.end())
            {
                mixer.remove_effect(found->second.effect);
                self.buses.erase(found);
            }
            it = self.zones.erase(it);
            continue;
        }
        reverb_settings blended = blend_reverb(it->second);
        auto found = self.buses.find(bus);
        if (found != self.buses.end() && !(blended.mix > 0.0f))
        {
            // Dry, the reverb keeps the room it had, so walking back into a zone moves no setting at once.
            blended.room_size = found->second.settings.room_size;
            blended.damping = found->second.settings.damping;
        }
        if (found == self.buses.end() || mixer.effect_params(found->second.effect) == nullptr)
        {
            const core::audio_effect_id effect = mixer.add_effect(bus, reverb_params(blended));
            if (effect != 0)
            {
                self.buses[bus] = {effect, blended};
            }
        }
        else if (!same(found->second.settings, blended))
        {
            mixer.set_effect_params(found->second.effect, reverb_params(blended));
            found->second.settings = blended;
        }
        ++it;
    }
}

std::uint32_t runtime::reverb_zone_mixer::effect_of(core::audio_bus_id bus) const noexcept
{
    const auto found = m_state->buses.find(bus);
    return found != m_state->buses.end() ? found->second.effect : 0;
}
