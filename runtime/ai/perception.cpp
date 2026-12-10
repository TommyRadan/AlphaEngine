// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ai/perception.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include <core/math/mat4.hpp>
#include <core/math/math.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/perception_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime::ai
{
    namespace
    {
        namespace math = core::math;

        math::vec3 forward_of(const node& owner)
        {
            const math::vec4 axis =
                owner.world_matrix() *
                math::vec4{math::world_forward.x, math::world_forward.y, math::world_forward.z, 0.0f};
            const math::vec3 forward{axis.x, axis.y, axis.z};
            const float length = math::length(forward);
            return length > 1e-6f ? forward / length : math::world_forward;
        }

        // Appends @p root and every node under it to @p nodes.
        void append_hierarchy(const node& root, std::vector<const node*>& nodes)
        {
            nodes.push_back(&root);
            for (const node* child : root.children())
            {
                append_hierarchy(*child, nodes);
            }
        }

        // Whether @p a and @p b hold the same value.
        bool same_value(const blackboard_value& a, const blackboard_value& b)
        {
            if (a.index() != b.index())
            {
                return false;
            }
            if (const auto* vector = std::get_if<math::vec3>(&a))
            {
                const math::vec3& other = std::get<math::vec3>(b);
                return vector->x == other.x && vector->y == other.y && vector->z == other.z;
            }
            return std::visit(
                [&b](const auto& held)
                {
                    using held_type = std::decay_t<decltype(held)>;
                    if constexpr (std::is_same_v<held_type, math::vec3>)
                    {
                        return false;
                    }
                    else
                    {
                        return held == std::get<held_type>(b);
                    }
                },
                a);
        }

        // Where in its update interval a seer first looks, as a fraction of
        // it: spread by its node's slot.
        double look_phase(const node& owner)
        {
            const double scaled = static_cast<double>(owner.handle().slot) * 0.6180339887498949;
            return scaled - std::floor(scaled);
        }
    } // namespace

    void perception_world::emit_noise(const core::math::dvec3& position, float radius, node* source)
    {
        noise made;
        made.position = position;
        made.radius = std::max(radius, 0.0f);
        if (source != nullptr)
        {
            made.source = source->handle();
        }
        if (m_noises.size() >= max_noises)
        {
            m_noises.erase(m_noises.begin(),
                           m_noises.begin() + static_cast<std::ptrdiff_t>(m_noises.size() - max_noises + 1));
        }
        m_noises.push_back(made);
    }

    void perception_world::update_one(node& owner,
                                      perception_component& perception,
                                      std::span<node* const> perceivables,
                                      const physics::world* physics,
                                      float delta_seconds)
    {
        const perception_settings& settings = perception.m_settings;
        const double delta = std::max(static_cast<double>(delta_seconds), 0.0);
        perception.m_clock += delta;
        const double now = perception.m_clock;
        // Positions are doubles and differences floats, so a seer far from
        // the world's origin sees and hears as one near it.
        const math::dvec3 position = owner.world_position();
        const math::dvec3 eye = position + math::dvec3{math::world_up * settings.eye_height};

        // Hearing: the nearest noise heard since the last update.
        std::optional<float> nearest_noise;
        for (const noise& made : m_noises)
        {
            if (made.source.get() == &owner)
            {
                continue;
            }
            const float distance = math::length(math::vec3{made.position - position});
            if (distance <= made.radius && distance <= settings.hearing_range &&
                (!nearest_noise.has_value() || distance < *nearest_noise))
            {
                nearest_noise = distance;
                perception.m_heard = made.position;
                perception.m_heard_source = made.source;
                perception.m_heard_at = now;
            }
        }
        if (perception.m_heard.has_value() &&
            now - perception.m_heard_at > static_cast<double>(settings.memory_seconds))
        {
            perception.m_heard.reset();
            perception.m_heard_source = {};
        }

        // Sight, when it is time to look.
        const double interval = std::max(static_cast<double>(settings.update_interval), 0.0);
        if (perception.m_since_look < 0.0)
        {
            perception.m_since_look = look_phase(owner) * interval;
        }
        const bool look = perception.m_look_now || perception.m_since_look + delta >= interval;
        perception.m_look_now = false;
        perception.m_since_look = look ? 0.0 : perception.m_since_look + delta;
        if (look)
        {
            const math::vec3 forward = forward_of(owner);
            const float half_angle = settings.sight_angle * 0.5f * std::numbers::pi_v<float> / 180.0f;
            const float cos_half = std::cos(std::min(half_angle, std::numbers::pi_v<float>));
            for (perceived_target& entry : perception.m_targets)
            {
                entry.visible = false;
            }
            // The seer's own bodies, and then each target's, are passed through.
            m_ignore.clear();
            append_hierarchy(owner, m_ignore);
            const std::size_t own_bodies = m_ignore.size();
            node* nearest = nullptr;
            float nearest_distance = 0.0f;
            for (node* target : perceivables)
            {
                if (target == &owner || target == nullptr)
                {
                    continue;
                }
                const perceivable_component* marker = target->get_component<perceivable_component>();
                const math::dvec3 aim = target->world_position() +
                                        math::dvec3{math::world_up * (marker != nullptr ? marker->aim_height : 0.0f)};
                const math::vec3 offset{aim - eye};
                const float distance = math::length(offset);
                if (distance > settings.sight_range || distance < 1e-4f)
                {
                    continue;
                }
                if (math::dot(offset / distance, forward) < cos_half)
                {
                    continue;
                }
                if (physics != nullptr)
                {
                    m_ignore.resize(own_bodies);
                    append_hierarchy(*target, m_ignore);
                    const std::optional<physics::raycast_hit> hit = physics->raycast(
                        math::dray{eye, offset / distance}, distance, false, settings.sight_layers, m_ignore);
                    if (hit.has_value() && hit->distance < distance - 0.01f)
                    {
                        continue;
                    }
                }
                const node_handle handle = target->handle();
                auto found = std::find_if(perception.m_targets.begin(),
                                          perception.m_targets.end(),
                                          [&](const perceived_target& entry) { return entry.target == handle; });
                if (found == perception.m_targets.end())
                {
                    perception.m_targets.push_back(perceived_target{handle});
                    found = perception.m_targets.end() - 1;
                }
                found->visible = true;
                found->last_position = target->world_position();
                found->last_seen = now;
                found->last_distance = distance;
                if (nearest == nullptr || distance < nearest_distance)
                {
                    nearest = target;
                    nearest_distance = distance;
                }
            }
            perception.m_nearest = nearest != nullptr ? nearest->handle() : node_handle{};
            // The most recently seen first, those seen at one look the
            // nearest first, so the front is the target it saw last.
            if (perception.m_targets.size() > 1)
            {
                std::sort(perception.m_targets.begin(),
                          perception.m_targets.end(),
                          [](const perceived_target& a, const perceived_target& b)
                          {
                              if (a.last_seen != b.last_seen)
                              {
                                  return a.last_seen > b.last_seen;
                              }
                              if (a.last_distance != b.last_distance)
                              {
                                  return a.last_distance < b.last_distance;
                              }
                              return a.target.slot < b.target.slot;
                          });
            }
        }
        // Forget what is gone, no longer perceivable, or out of mind; the order stays.
        const double memory = static_cast<double>(settings.memory_seconds);
        std::erase_if(perception.m_targets,
                      [&](const perceived_target& entry)
                      {
                          node* target = entry.target.get();
                          return target == nullptr || !target->is_effective_active() ||
                                 target->get_component<perceivable_component>() == nullptr ||
                                 (!entry.visible && now - entry.last_seen > memory);
                      });
        node* target = perception.m_nearest.get();
        if (target == nullptr || !std::any_of(perception.m_targets.begin(),
                                              perception.m_targets.end(),
                                              [&](const perceived_target& entry)
                                              { return entry.visible && entry.target == perception.m_nearest; }))
        {
            perception.m_nearest = {};
            target = nullptr;
        }

        // The node's behaviour tree hears of what changed, or else its state tree.
        behavior_tree_component* tree = owner.get_component<behavior_tree_component>();
        blackboard* board = tree != nullptr ? tree->board() : nullptr;
        if (board == nullptr)
        {
            state_tree_component* states = owner.get_component<state_tree_component>();
            board = states != nullptr ? states->board() : nullptr;
        }
        if (board != perception.m_written_board)
        {
            // Another tree: nothing is written on its blackboard yet.
            for (perception_component::written_key& written : perception.m_written)
            {
                written.value = std::monostate{};
                written.stamp = -1.0;
            }
            perception.m_written_board = board;
        }
        if (board != nullptr)
        {
            // Writes @p value, perceived at @p stamp, under @p key of the
            // seer's settings into @p written's record: a key is written
            // again when either moves.
            const auto write = [board](perception_component::written_key& written,
                                       const std::string& key,
                                       blackboard_value value,
                                       double stamp)
            {
                if (written.key != key)
                {
                    // A renamed key: what it wrote under the old name goes.
                    if (!written.key.empty() && !std::holds_alternative<std::monostate>(written.value))
                    {
                        board->erase(written.key);
                    }
                    written.key = key;
                    written.value = std::monostate{};
                    written.stamp = -1.0;
                }
                if (key.empty() || (same_value(value, written.value) && stamp == written.stamp))
                {
                    return;
                }
                if (std::holds_alternative<std::monostate>(value))
                {
                    board->erase(key);
                }
                else
                {
                    board->set(key, value);
                }
                written.value = std::move(value);
                written.stamp = stamp;
            };
            // When the seer perceived each value: the look that saw the
            // target, the noise heard; negative for none.
            node* source = perception.heard_source();
            const double seen_at = perception.m_targets.empty() ? -1.0 : perception.m_targets.front().last_seen;
            const double heard_at = perception.m_heard.has_value() ? perception.m_heard_at : -1.0;
            write(perception.m_written[0],
                  settings.target_key,
                  target != nullptr ? blackboard_value{target->handle()} : blackboard_value{},
                  target != nullptr ? seen_at : -1.0);
            write(perception.m_written[1],
                  settings.last_seen_key,
                  perception.m_targets.empty() ? blackboard_value{}
                                               : blackboard_value{perception.m_targets.front().last_position},
                  seen_at);
            write(perception.m_written[2],
                  settings.heard_key,
                  perception.m_heard.has_value() ? blackboard_value{*perception.m_heard} : blackboard_value{},
                  heard_at);
            write(perception.m_written[3],
                  settings.heard_source_key,
                  source != nullptr ? blackboard_value{source->handle()} : blackboard_value{},
                  source != nullptr ? heard_at : -1.0);
        }

        if constexpr (rendering_engine::debug_draw::enabled)
        {
            rendering_engine::render_world* world = owner.scene() != nullptr ? owner.scene()->world() : nullptr;
            if (m_debug_draw && world != nullptr)
            {
                const math::vec3 forward = forward_of(owner);
                const math::vec3 colour =
                    target != nullptr ? math::vec3{0.2f, 1.0f, 0.2f} : math::vec3{1.0f, 0.8f, 0.2f};
                const float half_angle = std::min(settings.sight_angle * 0.5f * std::numbers::pi_v<float> / 180.0f,
                                                  std::numbers::pi_v<float>);
                // Two axes across the forward one: the cone's rim is drawn around it.
                math::vec3 across = math::cross(forward, math::world_up);
                if (math::length(across) < 1e-4f)
                {
                    across = math::cross(forward, math::world_forward);
                }
                across = across / math::length(across);
                const math::vec3 other = math::cross(across, forward);
                constexpr int k_rim = 16;
                math::vec3 previous{};
                for (int step = 0; step <= k_rim; ++step)
                {
                    const float around = static_cast<float>(step) * 2.0f * std::numbers::pi_v<float> / k_rim;
                    const math::vec3 direction =
                        forward * std::cos(half_angle) +
                        (across * std::cos(around) + other * std::sin(around)) * std::sin(half_angle);
                    const math::vec3 rim = eye + direction * settings.sight_range;
                    if (step % 4 == 0)
                    {
                        rendering_engine::debug_draw::line(*world, eye, rim, colour);
                    }
                    if (step > 0)
                    {
                        rendering_engine::debug_draw::line(*world, previous, rim, colour);
                    }
                    previous = rim;
                }
                rendering_engine::debug_draw::sphere(
                    *world, position, settings.hearing_range, math::vec3{0.3f, 0.5f, 1.0f});
                for (const perceived_target& entry : perception.m_targets)
                {
                    if (entry.visible)
                    {
                        rendering_engine::debug_draw::line(*world, eye, entry.last_position, colour);
                    }
                }
            }
        }
    }

    void perception_world::update(scene_manager& scenes, const physics::world* physics, float delta_seconds)
    {
        // Every enabled scene's perceivable nodes, which every seer looks at.
        m_perceivables.clear();
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<perceivable_component>(
                [this](node& target, perceivable_component&)
                {
                    if (target.is_effective_active() && !target.is_destroy_pending())
                    {
                        m_perceivables.push_back(&target);
                    }
                });
        }
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<perception_component>(
                [&](node& owner, perception_component& perception)
                {
                    if (owner.is_effective_active() && !owner.is_destroy_pending())
                    {
                        update_one(owner, perception, m_perceivables, physics, delta_seconds);
                    }
                });
        }
        m_noises.clear();
    }
} // namespace runtime::ai
