// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/audio_middleware.hpp>

#include <cstddef>

#include <core/audio/audio.hpp>
#include <core/math/math.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    // A column shorter than this carries no direction (a zero-scale node).
    constexpr float k_degenerate_length = 1e-6f;

    core::math::vec3 unit_column(const core::math::mat4& world, std::size_t column, const core::math::vec3& fallback)
    {
        const core::math::vec3 axis{world.m[column * 4], world.m[column * 4 + 1], world.m[column * 4 + 2]};
        const float length = core::math::length(axis);
        return length > k_degenerate_length ? axis / length : fallback;
    }
} // namespace

runtime::audio_middleware::~audio_middleware() = default;

runtime::audio_3d_attributes runtime::audio_attributes_of(const core::math::mat4& world,
                                                          const core::math::vec3& velocity)
{
    audio_3d_attributes attributes;
    attributes.position = core::math::vec3{world.m[12], world.m[13], world.m[14]};
    attributes.velocity = velocity;
    attributes.forward = unit_column(world, 0, core::math::world_forward);
    // The up axis made perpendicular to the forward one, as a middleware
    // requires, in case the node is sheared by a non-uniform parent scale.
    const core::math::vec3 up = unit_column(world, 2, core::math::world_up);
    const core::math::vec3 upright = up - attributes.forward * core::math::dot(up, attributes.forward);
    const float length = core::math::length(upright);
    attributes.up = length > k_degenerate_length ? upright / length : core::math::reference_up(attributes.forward);
    return attributes;
}

void runtime::audio_middleware_driver::update(scene_manager& scenes,
                                              const core::audio& mixer,
                                              audio_middleware& middleware,
                                              double real_delta_seconds,
                                              double time_scale)
{
    // The listener the engine's arbitration chose: the most recently
    // attached enabled audio_listener_component.
    if (node* listener = active_listener_node(scenes, mixer); listener != nullptr)
    {
        const core::math::mat4 world = listener->world_matrix();
        const audio_velocity* own = nullptr;
        if (const auto* component = listener->get_component<audio_listener_component>())
        {
            own = &component->motion();
        }
        if (!m_has_listener || (own != nullptr && own->resets() != m_listener_resets))
        {
            m_listener.reset();
        }
        m_listener_resets = own != nullptr ? own->resets() : 0;
        core::math::vec3 velocity = m_listener.measure(listener->world_position(), real_delta_seconds);
        if (own != nullptr && own->is_explicit())
        {
            velocity = own->velocity();
        }
        middleware.set_listener(audio_attributes_of(world, velocity));
        m_has_listener = true;
    }
    else
    {
        m_has_listener = false;
    }

    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scenes.scene_at(index).each_visited<audio_event_component>(
            [real_delta_seconds](node& owner, audio_event_component& event) { event.sync(owner, real_delta_seconds); });
    }

    middleware.update(real_delta_seconds, time_scale);
}
