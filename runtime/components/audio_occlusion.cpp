// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/audio_occlusion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/math/math.hpp>
#include <core/math/ray.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;

    // A ray that hits within this distance of its end reached its end: the
    // surface it touched is the target's own.
    constexpr float k_end_tolerance = 1e-2f;

    // Adds @p target and each of its parents to @p nodes.
    void add_with_parents(std::vector<const runtime::node*>& nodes, const runtime::node* target)
    {
        for (const runtime::node* current = target; current != nullptr; current = current->parent())
        {
            nodes.push_back(current);
        }
    }

    // Whether a body on @p layers blocks the ray from @p from to @p to.
    bool blocked(const runtime::physics::world& world,
                 const math::vec3& from,
                 const math::vec3& to,
                 std::uint32_t layers,
                 std::span<const runtime::node* const> ignore)
    {
        const math::vec3 offset = to - from;
        const float length = math::length(offset);
        if (!(length > k_end_tolerance))
        {
            return false;
        }
        const std::optional<runtime::physics::raycast_hit> hit =
            world.raycast(math::ray{from, offset / length}, length, false, layers, ignore);
        return hit.has_value() && hit->distance < length - k_end_tolerance;
    }
} // namespace

float runtime::occlusion_amount(const physics::world& world,
                                const math::vec3& listener,
                                const math::vec3& source,
                                float radius,
                                std::uint32_t layers,
                                std::span<const node* const> ignore)
{
    const math::vec3 offset = source - listener;
    const float length = math::length(offset);
    if (!(length > k_end_tolerance))
    {
        return 0.0f;
    }
    const math::vec3 direction = offset / length;
    // Two axes across the line of sight, from whichever world axis lies furthest from it.
    const math::vec3 reference =
        std::abs(direction.z) < 0.9f ? math::vec3{0.0f, 0.0f, 1.0f} : math::vec3{1.0f, 0.0f, 0.0f};
    const math::vec3 across = math::normalize(math::cross(direction, reference));
    const math::vec3 other = math::cross(direction, across);
    const float spread = std::isfinite(radius) ? std::max(radius, 0.0f) : 0.0f;

    const std::array<math::vec3, 5> targets{
        source,
        source + across * spread,
        source - across * spread,
        source + other * spread,
        source - other * spread,
    };
    int count = 0;
    for (const math::vec3& target : targets)
    {
        count += blocked(world, listener, target, layers, ignore) ? 1 : 0;
    }
    return static_cast<float>(count) / static_cast<float>(targets.size());
}

void runtime::update_audio_occlusion(scene_manager& scenes,
                                     const physics::world& world,
                                     const core::audio& mixer,
                                     float delta_seconds)
{
    // The active listener's node: where the rays start, and a body that blocks none of them.
    const std::uint32_t active = mixer.active_listener_token();
    const node* listener = nullptr;
    for (std::size_t index = 0; index < scenes.scene_count() && listener == nullptr; ++index)
    {
        scenes.scene_at(index).each_visited<audio_listener_component>(
            [&listener, active](node& owner, audio_listener_component& component)
            {
                if (active != 0 && component.token() == active)
                {
                    listener = &owner;
                }
            });
    }

    std::vector<const node*> ignore;
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scenes.scene_at(index).each_visited<audio_source_component>(
            [&](node& owner, audio_source_component& source)
            {
                const audio_source_component::config& settings = source.configuration();
                if (!source.is_spatial())
                {
                    return;
                }
                float target = 0.0f;
                if (settings.occlusion && listener != nullptr && source.is_playing())
                {
                    ignore.clear();
                    add_with_parents(ignore, listener);
                    add_with_parents(ignore, &owner);
                    target = occlusion_amount(world,
                                              listener->world_position(),
                                              source.position(),
                                              settings.occlusion_radius,
                                              settings.occlusion_layers,
                                              ignore);
                }
                source.apply_occlusion(target, delta_seconds);
            });
    }
}
