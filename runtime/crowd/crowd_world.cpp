// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "runtime/crowd/crowd_world.hpp"

#include <algorithm>
#include <cmath>

#include <core/job_pool.hpp>

namespace runtime::crowd
{
    namespace
    {
        constexpr std::uint32_t no_index = 0xFFFFFFFFu;
    } // namespace

    struct crowd_world::impl
    {
        std::vector<archetype> archetypes;

        // The packed arrays, one entry per live agent.
        std::vector<core::math::dvec3> positions;
        std::vector<core::math::vec3> velocities;
        std::vector<core::math::dvec3> goals;
        std::vector<std::uint8_t> has_goal;
        std::vector<std::uint8_t> arrived;
        std::vector<archetype_id> kinds;
        std::vector<std::uint32_t> lanes;
        std::vector<detail_level> levels;
        std::vector<std::uint32_t> owner_slot; // dense index -> slot

        // The slots: each slot's dense index (no_index when free) and generation.
        std::vector<std::uint32_t> dense_of_slot;
        std::vector<std::uint32_t> generation_of_slot;
        std::vector<std::uint32_t> free_slots;

        std::uint64_t updates{0};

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
            velocities.emplace_back();
            goals.push_back(position);
            has_goal.push_back(0);
            arrived.push_back(0);
            kinds.push_back(kind);
            lanes.push_back(no_lane);
            levels.push_back(detail_level::full);
            owner_slot.push_back(slot);
            return agent_handle{slot, generation};
        }

        void remove(std::uint32_t dense)
        {
            const std::uint32_t last = static_cast<std::uint32_t>(positions.size() - 1);
            const std::uint32_t slot = owner_slot[dense];
            if (dense != last)
            {
                positions[dense] = positions[last];
                velocities[dense] = velocities[last];
                goals[dense] = goals[last];
                has_goal[dense] = has_goal[last];
                arrived[dense] = arrived[last];
                kinds[dense] = kinds[last];
                lanes[dense] = lanes[last];
                levels[dense] = levels[last];
                owner_slot[dense] = owner_slot[last];
                dense_of_slot[owner_slot[dense]] = dense;
            }
            positions.pop_back();
            velocities.pop_back();
            goals.pop_back();
            has_goal.pop_back();
            arrived.pop_back();
            kinds.pop_back();
            lanes.pop_back();
            levels.pop_back();
            owner_slot.pop_back();
            dense_of_slot[slot] = no_index;
            free_slots.push_back(slot);
        }

        agent_view view(std::uint32_t dense) const
        {
            agent_view out;
            out.handle = handle_at(dense);
            out.archetype = kinds[dense];
            out.position = positions[dense];
            out.velocity = velocities[dense];
            out.goal = goals[dense];
            out.has_goal = has_goal[dense] != 0;
            out.arrived = arrived[dense] != 0;
            out.lane = lanes[dense];
            out.level = levels[dense];
            return out;
        }

        /** @brief Moves one agent by @p dt; reads and writes its own entries alone. */
        void step(std::size_t dense, double dt) noexcept
        {
            core::math::vec3& velocity = velocities[dense];
            if (has_goal[dense] == 0 || arrived[dense] != 0)
            {
                velocity = core::math::vec3{0.0f, 0.0f, 0.0f};
                return;
            }
            const archetype& kind = archetypes[kinds[dense]];
            core::math::dvec3& position = positions[dense];
            const core::math::vec3 to_goal = core::math::relative_to(goals[dense], position);
            const float distance = std::sqrt(core::math::dot(to_goal, to_goal));
            if (distance <= kind.arrival_radius)
            {
                velocity = core::math::vec3{0.0f, 0.0f, 0.0f};
                arrived[dense] = 1;
                return;
            }

            // The speed that still stops at the goal at the archetype's
            // acceleration, capped at its top speed.
            const float step_seconds = static_cast<float>(dt);
            const float stopping_speed = std::sqrt(2.0f * kind.max_acceleration * distance);
            const float speed = std::min(kind.max_speed, stopping_speed);
            const core::math::vec3 desired = to_goal * (speed / distance);

            core::math::vec3 change = desired - velocity;
            const float change_length = std::sqrt(core::math::dot(change, change));
            const float max_change = kind.max_acceleration * step_seconds;
            if (change_length > max_change && change_length > 0.0f)
            {
                change = change * (max_change / change_length);
            }
            velocity = velocity + change;

            core::math::vec3 travel = velocity * step_seconds;
            const float travel_length = std::sqrt(core::math::dot(travel, travel));
            if (travel_length >= distance)
            {
                // It reaches the goal within the step: it stops there.
                position = goals[dense];
                velocity = core::math::vec3{0.0f, 0.0f, 0.0f};
                arrived[dense] = 1;
                return;
            }
            position += core::math::dvec3{travel};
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
        m_impl->goals[dense] = goal;
        m_impl->has_goal[dense] = 1;
        m_impl->arrived[dense] = 0;
        return true;
    }

    bool crowd_world::clear_goal(agent_handle agent)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        m_impl->goals[dense] = m_impl->positions[dense];
        m_impl->has_goal[dense] = 0;
        m_impl->arrived[dense] = 0;
        m_impl->velocities[dense] = core::math::vec3{0.0f, 0.0f, 0.0f};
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
        m_impl->velocities[dense] = core::math::vec3{0.0f, 0.0f, 0.0f};
        m_impl->arrived[dense] = 0;
        return true;
    }

    bool crowd_world::set_lane(agent_handle agent, std::uint32_t lane)
    {
        const std::uint32_t dense = m_impl->dense_index(agent);
        if (dense == no_index)
        {
            return false;
        }
        m_impl->lanes[dense] = lane;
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

    void crowd_world::update(double delta_seconds, core::job_pool* jobs)
    {
        ++m_impl->updates;
        if (delta_seconds <= 0.0 || m_impl->positions.empty())
        {
            return;
        }
        const std::size_t count = m_impl->positions.size();
        const std::size_t batches = (count + batch_size - 1) / batch_size;
        impl& state = *m_impl;
        const auto run_batch = [&state, count, delta_seconds](std::size_t batch)
        {
            const std::size_t end = std::min(count, (batch + 1) * batch_size);
            for (std::size_t dense = batch * batch_size; dense < end; ++dense)
            {
                state.step(dense, delta_seconds);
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
    }

    std::uint64_t crowd_world::updates() const noexcept
    {
        return m_impl->updates;
    }
} // namespace runtime::crowd
