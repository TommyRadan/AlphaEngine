// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "runtime/crowd/crowd_world.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <core/job_pool.hpp>
#include <core/math/dmat4.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <runtime/components/crowd_lane_component.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime::crowd
{
    namespace
    {
        constexpr std::uint32_t no_index = 0xFFFFFFFFu;

        /** @brief How far ahead along its lane an agent steers for, in metres. */
        constexpr double lane_lookahead = 1.5;

        const core::math::vec3 zero{0.0f, 0.0f, 0.0f};

        // A well-mixed hash of a number (splitmix64's finaliser).
        std::uint64_t mix(std::uint64_t value) noexcept
        {
            value ^= value >> 30U;
            value *= 0xBF58476D1CE4E5B9ull;
            value ^= value >> 27U;
            value *= 0x94D049BB133111EBull;
            value ^= value >> 31U;
            return value;
        }

        float length_of(const core::math::vec3& v) noexcept
        {
            return std::sqrt(core::math::dot(v, v));
        }

        core::math::vec3 clamped(const core::math::vec3& v, float most) noexcept
        {
            const float size = length_of(v);
            return size > most && size > 0.0f ? v * (most / size) : v;
        }

        // The key of the hash cell at (x, y).
        std::uint64_t cell_key(std::int64_t x, std::int64_t y) noexcept
        {
            return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32U) | static_cast<std::uint32_t>(y);
        }

        struct lane_source
        {
            node_handle owner;
            lane_id lane{no_lane};
            bool seen{false};
        };
    } // namespace

    struct crowd_world::impl
    {
        std::vector<archetype> archetypes;

        // The packed arrays, one entry per live agent.
        std::vector<core::math::dvec3> positions;
        std::vector<core::math::vec3> velocities;
        std::vector<core::math::dvec3> goals;
        std::vector<movement> movements;
        std::vector<std::uint8_t> arrived;
        std::vector<archetype_id> kinds;
        std::vector<lane_id> lanes_of;
        std::vector<double> lane_distances;
        std::vector<std::uint32_t> lane_hops;
        std::vector<flow_id> flows_of;
        std::vector<detail_level> levels;
        std::vector<std::uint32_t> owner_slot; // dense index -> slot

        // The slots: each slot's dense index (no_index when free) and generation.
        std::vector<std::uint32_t> dense_of_slot;
        std::vector<std::uint32_t> generation_of_slot;
        std::vector<std::uint32_t> free_slots;

        lane_network lanes;
        std::vector<lane_source> lane_sources;
        std::vector<std::optional<flow_field>> flows;
        avoidance_settings avoidance;

        // The update's scratch: the state the agents move to, and the hash.
        std::vector<core::math::dvec3> next_positions;
        std::vector<core::math::vec3> next_velocities;
        std::vector<std::pair<std::uint64_t, std::uint32_t>> cells; // key, dense index, sorted
        double cell_size{1.0};

        std::uint64_t updates{0};
        bool debug_draw{false};

        std::uint32_t dense_index(agent_handle agent) const noexcept
        {
            if (agent.generation == 0 || agent.slot >= dense_of_slot.size() ||
                generation_of_slot[agent.slot] != agent.generation)
            {
                return no_index;
            }
            return dense_of_slot[agent.slot];
        }

        agent_handle handle_at(std::uint32_t dense) const noexcept
        {
            const std::uint32_t slot = owner_slot[dense];
            return agent_handle{slot, generation_of_slot[slot]};
        }

        template<typename Fn>
        void each_array(Fn&& fn)
        {
            fn(positions);
            fn(velocities);
            fn(goals);
            fn(movements);
            fn(arrived);
            fn(kinds);
            fn(lanes_of);
            fn(lane_distances);
            fn(lane_hops);
            fn(flows_of);
            fn(levels);
            fn(owner_slot);
        }

        agent_handle add(archetype_id kind, const core::math::dvec3& position)
        {
            std::uint32_t slot = 0;
            if (!free_slots.empty())
            {
                // The lowest free slot first, so the handles a run gives do
                // not depend on the order agents were despawned in.
                auto lowest = std::min_element(free_slots.begin(), free_slots.end());
                slot = *lowest;
                *lowest = free_slots.back();
                free_slots.pop_back();
            }
            else
            {
                slot = static_cast<std::uint32_t>(dense_of_slot.size());
                dense_of_slot.push_back(no_index);
                generation_of_slot.push_back(0);
            }
            std::uint32_t& generation = generation_of_slot[slot];
            generation = generation == 0xFFFFFFFFu ? 1 : generation + 1;

            dense_of_slot[slot] = static_cast<std::uint32_t>(positions.size());
            positions.push_back(position);
            velocities.push_back(zero);
            goals.push_back(position);
            movements.push_back(movement::none);
            arrived.push_back(0);
            kinds.push_back(kind);
            lanes_of.push_back(no_lane);
            lane_distances.push_back(0.0);
            lane_hops.push_back(0);
            flows_of.push_back(no_flow);
            levels.push_back(detail_level::full);
            owner_slot.push_back(slot);
            return agent_handle{slot, generation};
        }

        void remove(std::uint32_t dense)
        {
            const std::uint32_t last = static_cast<std::uint32_t>(positions.size() - 1);
            const std::uint32_t slot = owner_slot[dense];
            each_array(
                [dense, last](auto& array)
                {
                    array[dense] = array[last];
                    array.pop_back();
                });
            if (dense != last)
            {
                dense_of_slot[owner_slot[dense]] = dense;
            }
            dense_of_slot[slot] = no_index;
            free_slots.push_back(slot);
        }

        // Stops the agent at dense where it stands, going nowhere.
        void stop(std::uint32_t dense)
        {
            movements[dense] = movement::none;
            lanes_of[dense] = no_lane;
            flows_of[dense] = no_flow;
            arrived[dense] = 0;
            velocities[dense] = zero;
        }

        agent_view view(std::uint32_t dense) const
        {
            agent_view out;
            out.handle = handle_at(dense);
            out.archetype = kinds[dense];
            out.position = positions[dense];
            out.velocity = velocities[dense];
            out.moving = movements[dense];
            out.goal = goals[dense];
            out.has_goal = movements[dense] == movement::goal;
            out.arrived = arrived[dense] != 0;
            out.lane = lanes_of[dense];
            out.lane_distance = lane_distances[dense];
            out.flow = flows_of[dense];
            out.level = levels[dense];
            return out;
        }

        const flow_field* flow(flow_id id) const noexcept
        {
            return id < flows.size() && flows[id] ? &*flows[id] : nullptr;
        }

        // The agent's place across its lane, from -0.4 to 0.4 of its width, from its slot alone.
        float lane_offset(std::uint32_t dense) const noexcept
        {
            const std::uint64_t hash = mix(owner_slot[dense] + 0x9E3779B97F4A7C15ull);
            return static_cast<float>(static_cast<double>(hash >> 11U) / 9007199254740992.0) * 0.8f - 0.4f;
        }

        // The hash of the agents over the ground, by the cells of positions.
        void build_cells()
        {
            float widest = 0.0f;
            for (const archetype& kind : archetypes)
            {
                widest = std::max(widest, kind.radius);
            }
            cell_size = std::max(0.5, 2.0 * widest + avoidance.margin);
            cells.resize(positions.size());
            for (std::uint32_t dense = 0; dense < positions.size(); ++dense)
            {
                const auto x = static_cast<std::int64_t>(std::floor(positions[dense].x / cell_size));
                const auto y = static_cast<std::int64_t>(std::floor(positions[dense].y / cell_size));
                cells[dense] = {cell_key(x, y), dense};
            }
            std::sort(cells.begin(), cells.end());
        }

        // Calls visit(j) for every other agent in the 3x3 cells around the agent at dense, in a fixed order.
        template<typename Fn>
        void each_neighbour(std::uint32_t dense, Fn&& visit) const
        {
            const auto x = static_cast<std::int64_t>(std::floor(positions[dense].x / cell_size));
            const auto y = static_cast<std::int64_t>(std::floor(positions[dense].y / cell_size));
            for (std::int64_t dy = -1; dy <= 1; ++dy)
            {
                for (std::int64_t dx = -1; dx <= 1; ++dx)
                {
                    const std::uint64_t key = cell_key(x + dx, y + dy);
                    auto it =
                        std::lower_bound(cells.begin(), cells.end(), std::pair<std::uint64_t, std::uint32_t>{key, 0});
                    for (; it != cells.end() && it->first == key; ++it)
                    {
                        if (it->second != dense)
                        {
                            visit(it->second);
                        }
                    }
                }
            }
        }

        // The way from the agent at dense to the agent at other in the ground plane, for a push: their offset,
        // or a fixed direction by slot when they stand on one point.
        core::math::vec3 apart(std::uint32_t dense, std::uint32_t other, float& distance) const noexcept
        {
            core::math::vec3 offset = core::math::relative_to(positions[dense], positions[other]);
            offset.z = 0.0f;
            distance = length_of(offset);
            if (distance > 1.0e-5f)
            {
                return offset * (1.0f / distance);
            }
            const float sign = owner_slot[dense] < owner_slot[other] ? -1.0f : 1.0f;
            return core::math::vec3{sign, 0.0f, 0.0f};
        }

        /**
         * @brief The velocity the agent at dense wants and where it is going,
         *        writing what it learns of its own way (arrival, its lane)
         *        to its own entries alone.
         */
        core::math::vec3 desired_velocity(std::uint32_t dense, float& speed_cap)
        {
            const archetype& kind = archetypes[kinds[dense]];
            const core::math::dvec3& position = positions[dense];
            speed_cap = kind.max_speed;
            if (arrived[dense] != 0)
            {
                return zero;
            }
            switch (movements[dense])
            {
            case movement::none:
                return zero;
            case movement::goal:
            {
                const core::math::vec3 to_goal = core::math::relative_to(goals[dense], position);
                const float distance = length_of(to_goal);
                if (distance <= kind.arrival_radius)
                {
                    arrived[dense] = 1;
                    return zero;
                }
                const float speed = std::min(kind.max_speed, std::sqrt(2.0f * kind.max_acceleration * distance));
                return to_goal * (speed / distance);
            }
            case movement::lane:
            {
                const lane_id lane = lanes_of[dense];
                if (!lanes.contains(lane))
                {
                    movements[dense] = movement::none;
                    lanes_of[dense] = no_lane;
                    return zero;
                }
                const lane_desc& desc = *lanes.desc(lane);
                if (desc.speed_limit > 0.0f)
                {
                    speed_cap = std::min(speed_cap, desc.speed_limit);
                }
                const double length = lanes.length(lane);
                const double ahead = lane_distances[dense] + lane_lookahead;
                // The lane's last end, with nowhere to go on: it slows to stop there.
                const bool last = lanes.next(lane).empty();
                const core::math::vec3 along = lanes.direction_at(lane, std::min(ahead, length));
                const core::math::vec3 across{-along.y, along.x, 0.0f};
                const core::math::dvec3 offset{across * (lane_offset(dense) * desc.width)};
                const core::math::dvec3 target = lanes.point_at(lane, ahead) + offset;
                const core::math::vec3 to_target = core::math::relative_to(target, position);
                const float distance = length_of(to_target);
                if (distance <= 1.0e-5f)
                {
                    return zero;
                }
                float speed = speed_cap;
                if (last)
                {
                    // Measured straight to its place at the end, not along the lane, as a goal's is.
                    const float remaining =
                        length_of(core::math::relative_to(lanes.point_at(lane, length) + offset, position));
                    if (remaining <= kind.arrival_radius)
                    {
                        arrived[dense] = 1;
                        return zero;
                    }
                    speed = std::min(speed, std::sqrt(2.0f * kind.max_acceleration * remaining));
                }
                return to_target * (speed / distance);
            }
            case movement::flow:
            {
                const flow_field* field = flow(flows_of[dense]);
                if (field == nullptr)
                {
                    movements[dense] = movement::none;
                    flows_of[dense] = no_flow;
                    return zero;
                }
                core::math::vec3 to_goal = core::math::relative_to(field->goal, position);
                to_goal.z = 0.0f;
                const float distance = length_of(to_goal);
                if (distance <= kind.arrival_radius)
                {
                    arrived[dense] = 1;
                    return zero;
                }
                const core::math::vec3 way = field->direction_at(position);
                const float speed = std::min(kind.max_speed, std::sqrt(2.0f * kind.max_acceleration * distance));
                return way * speed;
            }
            }
            return zero;
        }

        // Moves the agent at dense by dt into next_positions and next_velocities, reading every other agent's
        // state from before the update.
        void step(std::uint32_t dense, double dt)
        {
            const archetype& kind = archetypes[kinds[dense]];
            float speed_cap = kind.max_speed;
            core::math::vec3 desired = desired_velocity(dense, speed_cap);

            if (avoidance.enabled)
            {
                core::math::vec3 push = zero;
                each_neighbour(dense,
                               [&](std::uint32_t other)
                               {
                                   const float reach = kind.radius + archetypes[kinds[other]].radius + avoidance.margin;
                                   float distance = 0.0f;
                                   const core::math::vec3 away = apart(dense, other, distance);
                                   if (distance < reach)
                                   {
                                       push = push + away * ((reach - distance) / reach);
                                   }
                               });
                desired = desired + push * (avoidance.strength * kind.max_speed);
                desired = clamped(desired, std::max(speed_cap, kind.max_speed));
            }

            const auto seconds = static_cast<float>(dt);
            const core::math::vec3 change = clamped(desired - velocities[dense], kind.max_acceleration * seconds);
            core::math::vec3 velocity = velocities[dense] + change;
            if (arrived[dense] != 0 && length_of(desired) <= 1.0e-5f)
            {
                velocity = zero;
            }
            const core::math::vec3 travel = velocity * seconds;
            core::math::dvec3 position = positions[dense] + core::math::dvec3{travel};

            if (movements[dense] == movement::goal && arrived[dense] == 0)
            {
                // It reaches the goal within the step: it stops there.
                const float distance = length_of(core::math::relative_to(goals[dense], positions[dense]));
                if (length_of(travel) >= distance)
                {
                    position = goals[dense];
                    velocity = zero;
                    arrived[dense] = 1;
                }
            }
            else if (movements[dense] == movement::lane && arrived[dense] == 0)
            {
                advance_lane(dense, travel);
            }
            next_positions[dense] = position;
            next_velocities[dense] = velocity;
        }

        // Carries the agent at dense along its lane by how far travel took it, and through a junction past its end.
        void advance_lane(std::uint32_t dense, const core::math::vec3& travel)
        {
            lane_id lane = lanes_of[dense];
            double& distance = lane_distances[dense];
            distance += std::max(0.0f, core::math::dot(travel, lanes.direction_at(lane, distance)));
            while (distance >= lanes.length(lane))
            {
                const std::span<const lane_id> next = lanes.next(lane);
                if (next.empty())
                {
                    distance = lanes.length(lane);
                    break;
                }
                distance -= lanes.length(lane);
                const std::uint64_t pick = mix((std::uint64_t{owner_slot[dense]} << 32U) ^ lane_hops[dense]);
                lane = next[pick % next.size()];
                ++lane_hops[dense];
                lanes_of[dense] = lane;
            }
        }

        // One pass moving each overlapping pair apart by half their overlap each, into next_positions.
        void separate(std::uint32_t dense)
        {
            const float radius = archetypes[kinds[dense]].radius;
            core::math::vec3 shift = zero;
            each_neighbour(dense,
                           [&](std::uint32_t other)
                           {
                               const float reach = radius + archetypes[kinds[other]].radius;
                               float distance = 0.0f;
                               const core::math::vec3 away = apart(dense, other, distance);
                               if (distance < reach)
                               {
                                   shift = shift + away * (0.5f * (reach - distance));
                               }
                           });
            next_positions[dense] = positions[dense] + core::math::dvec3{shift};
        }
    };

    crowd_world::crowd_world() : m_impl{new impl{}} {}

    crowd_world::~crowd_world()
    {
        delete m_impl;
    }

    archetype_id crowd_world::add_archetype(const archetype& kind)
    {
        if (const auto existing = find_archetype(kind.name))
        {
            m_impl->archetypes[*existing] = kind;
            return *existing;
        }
        m_impl->archetypes.push_back(kind);
        return static_cast<archetype_id>(m_impl->archetypes.size() - 1);
    }

    std::optional<archetype_id> crowd_world::find_archetype(std::string_view name) const
    {
        for (std::size_t i = 0; i < m_impl->archetypes.size(); ++i)
        {
            if (m_impl->archetypes[i].name == name)
            {
                return static_cast<archetype_id>(i);
            }
        }
        return std::nullopt;
    }

    const archetype* crowd_world::archetype_of(archetype_id id) const
    {
        return id < m_impl->archetypes.size() ? &m_impl->archetypes[id] : nullptr;
    }

    const std::vector<archetype>& crowd_world::archetypes() const noexcept
    {
        return m_impl->archetypes;
    }

    agent_handle crowd_world::spawn(archetype_id kind, const core::math::dvec3& position)
    {
        if (kind >= m_impl->archetypes.size())
        {
            return agent_handle{};
        }
        return m_impl->add(kind, position);
    }

    std::vector<agent_handle> crowd_world::spawn(archetype_id kind, std::span<const core::math::dvec3> positions)
    {
        std::vector<agent_handle> out;
        if (kind >= m_impl->archetypes.size())
        {
            return out;
        }
        out.reserve(positions.size());
        for (const core::math::dvec3& position : positions)
        {
            out.push_back(m_impl->add(kind, position));
        }
        return out;
    }

    bool crowd_world::despawn(agent_handle agent)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        m_impl->remove(dense);
        return true;
    }

    void crowd_world::clear()
    {
        while (!m_impl->positions.empty())
        {
            m_impl->remove(static_cast<std::uint32_t>(m_impl->positions.size() - 1));
        }
    }

    bool crowd_world::alive(agent_handle agent) const noexcept
    {
        return m_impl->dense_index(agent) != no_index;
    }

    std::size_t crowd_world::count() const noexcept
    {
        return m_impl->positions.size();
    }

    std::size_t crowd_world::count(archetype_id kind) const
    {
        return static_cast<std::size_t>(std::count(m_impl->kinds.begin(), m_impl->kinds.end(), kind));
    }

    bool crowd_world::set_goal(agent_handle agent, const core::math::dvec3& goal)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        // An agent sent somewhere else keeps its speed.
        const core::math::vec3 velocity = m_impl->velocities[dense];
        m_impl->stop(dense);
        m_impl->velocities[dense] = velocity;
        m_impl->goals[dense] = goal;
        m_impl->movements[dense] = movement::goal;
        return true;
    }

    bool crowd_world::clear_goal(agent_handle agent)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        m_impl->stop(dense);
        m_impl->goals[dense] = m_impl->positions[dense];
        return true;
    }

    bool crowd_world::place(agent_handle agent, const core::math::dvec3& position)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        m_impl->positions[dense] = position;
        m_impl->velocities[dense] = zero;
        m_impl->arrived[dense] = 0;
        if (m_impl->movements[dense] == movement::lane)
        {
            m_impl->lane_distances[dense] = m_impl->lanes.project(m_impl->lanes_of[dense], position);
        }
        return true;
    }

    bool crowd_world::set_lane(agent_handle agent, lane_id lane)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index || (lane != no_lane && !m_impl->lanes.contains(lane)))
        {
            return false;
        }
        const core::math::vec3 velocity = m_impl->velocities[dense];
        m_impl->stop(dense);
        if (lane != no_lane)
        {
            // An agent turning onto a lane keeps its speed.
            m_impl->velocities[dense] = velocity;
            m_impl->movements[dense] = movement::lane;
            m_impl->lanes_of[dense] = lane;
            m_impl->lane_distances[dense] = m_impl->lanes.project(lane, m_impl->positions[dense]);
        }
        return true;
    }

    bool crowd_world::set_flow(agent_handle agent, flow_id flow)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index || (flow != no_flow && m_impl->flow(flow) == nullptr))
        {
            return false;
        }
        const core::math::vec3 velocity = m_impl->velocities[dense];
        m_impl->stop(dense);
        if (flow != no_flow)
        {
            m_impl->velocities[dense] = velocity;
            m_impl->movements[dense] = movement::flow;
            m_impl->flows_of[dense] = flow;
        }
        return true;
    }

    bool crowd_world::set_level(agent_handle agent, detail_level level)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        m_impl->levels[dense] = level;
        return true;
    }

    std::optional<agent_view> crowd_world::get(agent_handle agent) const
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return std::nullopt;
        }
        return m_impl->view(dense);
    }

    std::vector<agent_handle>
    crowd_world::agents_within(const core::math::dvec3& center, double radius, std::optional<archetype_id> kind) const
    {
        std::vector<agent_handle> out;
        const double radius_squared = radius * radius;
        for (std::uint32_t dense = 0; dense < m_impl->positions.size(); ++dense)
        {
            if (kind && m_impl->kinds[dense] != *kind)
            {
                continue;
            }
            const core::math::dvec3 offset = m_impl->positions[dense] - center;
            if (core::math::dot(offset, offset) <= radius_squared)
            {
                out.push_back(m_impl->handle_at(dense));
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    void crowd_world::each(const std::function<void(const agent_view&)>& visit) const
    {
        for (std::uint32_t dense = 0; dense < m_impl->positions.size(); ++dense)
        {
            visit(m_impl->view(dense));
        }
    }

    lane_network& crowd_world::lanes() noexcept
    {
        return m_impl->lanes;
    }

    const lane_network& crowd_world::lanes() const noexcept
    {
        return m_impl->lanes;
    }

    void crowd_world::sync_lanes(scene_manager& scenes)
    {
        impl& self = *m_impl;
        for (lane_source& source : self.lane_sources)
        {
            source.seen = false;
        }
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each_visited<crowd_lane_component>(
                [&self](node& owner, crowd_lane_component& component)
                {
                    lane_desc desc;
                    desc.width = component.width;
                    desc.speed_limit = component.speed_limit;
                    const core::math::dmat4 matrix = owner.world_matrix();
                    desc.points.reserve(component.points.size());
                    for (const core::math::vec3& point : component.points)
                    {
                        desc.points.push_back(core::math::transform_point(matrix, point));
                    }
                    const node_handle handle = owner.handle();
                    auto found = std::find_if(self.lane_sources.begin(),
                                              self.lane_sources.end(),
                                              [&handle](const lane_source& source) { return source.owner == handle; });
                    if (found == self.lane_sources.end())
                    {
                        const lane_id lane = self.lanes.add(desc);
                        if (lane != no_lane)
                        {
                            self.lane_sources.push_back(lane_source{handle, lane, true});
                        }
                        return;
                    }
                    found->seen = true;
                    const lane_desc* current = self.lanes.desc(found->lane);
                    const bool same = current != nullptr && current->width == desc.width &&
                                      current->speed_limit == desc.speed_limit && current->points == desc.points;
                    if (!same && !self.lanes.update(found->lane, desc))
                    {
                        // Fewer than two points: no lane while it stays so.
                        found->seen = false;
                    }
                });
        }
        std::erase_if(self.lane_sources,
                      [&self](const lane_source& source)
                      {
                          if (!source.seen)
                          {
                              self.lanes.remove(source.lane);
                          }
                          return !source.seen;
                      });
    }

    bool crowd_world::remove_lane(lane_id lane)
    {
        if (!m_impl->lanes.remove(lane))
        {
            return false;
        }
        for (std::uint32_t dense = 0; dense < m_impl->positions.size(); ++dense)
        {
            if (m_impl->lanes_of[dense] == lane)
            {
                m_impl->stop(dense);
            }
        }
        std::erase_if(m_impl->lane_sources, [lane](const lane_source& source) { return source.lane == lane; });
        return true;
    }

    lane_id crowd_world::lane_of(const node& owner) const
    {
        const node_handle handle = owner.handle();
        for (const lane_source& source : m_impl->lane_sources)
        {
            if (source.owner == handle)
            {
                return source.lane;
            }
        }
        return no_lane;
    }

    flow_id crowd_world::add_flow_field(flow_field field)
    {
        std::vector<std::optional<flow_field>>& flows = m_impl->flows;
        flow_id id = 0;
        while (id < flows.size() && flows[id])
        {
            ++id;
        }
        if (id == flows.size())
        {
            flows.emplace_back();
        }
        flows[id] = std::move(field);
        return id;
    }

    bool crowd_world::remove_flow_field(flow_id flow)
    {
        if (m_impl->flow(flow) == nullptr)
        {
            return false;
        }
        m_impl->flows[flow].reset();
        for (std::uint32_t dense = 0; dense < m_impl->positions.size(); ++dense)
        {
            if (m_impl->flows_of[dense] == flow)
            {
                m_impl->stop(dense);
            }
        }
        return true;
    }

    const flow_field* crowd_world::flow_field_of(flow_id flow) const
    {
        return m_impl->flow(flow);
    }

    void crowd_world::set_avoidance(const avoidance_settings& settings)
    {
        m_impl->avoidance = settings;
        m_impl->avoidance.margin = std::max(settings.margin, 0.0f);
        m_impl->avoidance.strength = std::max(settings.strength, 0.0f);
        m_impl->avoidance.iterations = std::clamp(settings.iterations, 0, 8);
    }

    const avoidance_settings& crowd_world::avoidance() const noexcept
    {
        return m_impl->avoidance;
    }

    void crowd_world::update(double delta_seconds, core::job_pool* jobs)
    {
        impl& self = *m_impl;
        ++self.updates;
        const std::size_t count = self.positions.size();
        if (delta_seconds <= 0.0 || count == 0)
        {
            return;
        }
        const std::size_t batches = (count + batch_size - 1) / batch_size;
        const auto run = [jobs, batches, count](const auto& body)
        {
            const auto run_batch = [&body, count](std::size_t batch)
            {
                const std::size_t end = std::min(count, (batch + 1) * batch_size);
                for (std::size_t dense = batch * batch_size; dense < end; ++dense)
                {
                    body(static_cast<std::uint32_t>(dense));
                }
            };
            if (jobs != nullptr && batches > 1)
            {
                jobs->parallel_for(batches, run_batch, 1);
            }
            else
            {
                for (std::size_t batch = 0; batch < batches; ++batch)
                {
                    run_batch(batch);
                }
            }
        };

        self.next_positions.resize(count);
        self.next_velocities.resize(count);
        if (self.avoidance.enabled)
        {
            self.build_cells();
        }
        run([&self, delta_seconds](std::uint32_t dense) { self.step(dense, delta_seconds); });
        std::swap(self.positions, self.next_positions);
        std::swap(self.velocities, self.next_velocities);

        if (self.avoidance.enabled)
        {
            for (int pass = 0; pass < self.avoidance.iterations; ++pass)
            {
                self.build_cells();
                run([&self](std::uint32_t dense) { self.separate(dense); });
                std::swap(self.positions, self.next_positions);
            }
        }
    }

    std::uint64_t crowd_world::updates() const noexcept
    {
        return m_impl->updates;
    }

    void crowd_world::set_debug_draw(bool enabled) noexcept
    {
        m_impl->debug_draw = enabled;
    }

    bool crowd_world::debug_draw() const noexcept
    {
        return m_impl->debug_draw;
    }

    void crowd_world::draw_debug(rendering_engine::render_world& target) const
    {
        if constexpr (rendering_engine::debug_draw::enabled)
        {
            const impl& self = *m_impl;
            if (!self.debug_draw)
            {
                return;
            }
            const core::math::vec3 lift{0.0f, 0.0f, 0.1f};
            const core::math::vec3 lane_color{0.2f, 0.9f, 0.5f};
            const core::math::vec3 junction_color{1.0f, 0.8f, 0.2f};
            const core::math::vec3 flow_color{0.4f, 0.6f, 1.0f};
            for (const lane_id lane : self.lanes.ids())
            {
                const std::span<const core::math::dvec3> points = self.lanes.polyline(lane);
                for (std::size_t index = 1; index < points.size(); ++index)
                {
                    const bool last = index + 1 == points.size();
                    const core::math::vec3 from = core::math::vec3{points[index - 1]} + lift;
                    const core::math::vec3 to = core::math::vec3{points[index]} + lift;
                    if (last)
                    {
                        rendering_engine::debug_draw::arrow(target, from, to, lane_color);
                    }
                    else
                    {
                        rendering_engine::debug_draw::line(target, from, to, lane_color);
                    }
                }
                if (!self.lanes.next(lane).empty())
                {
                    rendering_engine::debug_draw::sphere(
                        target, core::math::vec3{points.back()} + lift, self.lanes.junction_radius(), junction_color);
                }
            }
            for (const std::optional<flow_field>& field : self.flows)
            {
                if (!field)
                {
                    continue;
                }
                // At most about 4096 arrows a field: a large grid draws every few cells.
                const std::size_t cells = field->grid.cell_count();
                const auto stride =
                    static_cast<std::uint32_t>(std::max<double>(1.0, std::ceil(std::sqrt(cells / 4096.0))));
                const float reach = field->grid.cell_size * 0.4f;
                for (std::uint32_t y = 0; y < field->grid.height; y += stride)
                {
                    for (std::uint32_t x = 0; x < field->grid.width; x += stride)
                    {
                        const std::uint32_t cell = y * field->grid.width + x;
                        if (!field->reachable(cell))
                        {
                            continue;
                        }
                        const core::math::dvec3 center = field->grid.center_of(cell);
                        const core::math::vec3 way = field->direction_at(center);
                        const core::math::vec3 from = core::math::vec3{center} + lift;
                        rendering_engine::debug_draw::arrow(target, from, from + way * reach, flow_color);
                    }
                }
                rendering_engine::debug_draw::sphere(target, core::math::vec3{field->goal} + lift, 0.5f, flow_color);
            }
        }
    }
} // namespace runtime::crowd
