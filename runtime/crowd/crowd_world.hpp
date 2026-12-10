// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_world.hpp
 * @brief Mass crowds: thousands of agents kept as packed arrays outside the
 *        scene graph, each far cheaper than a node with components.
 *
 * **Agents.** An agent is a slot of the world's packed arrays — its
 * position (doubles), velocity, goal, lane, level of detail and archetype —
 * named by an @ref agent_handle, a slot and a generation, which reads as
 * gone once the agent is despawned, even after a later agent reuses its
 * slot. The arrays stay dense: despawning moves the last agent into the
 * hole, so an update walks one run of memory.
 *
 * **Archetypes.** An @ref archetype is what its agents share: a name, a
 * radius, the fastest they move and speed up, and how near a goal counts as
 * reached. Agents are spawned by archetype, one at a time or many at once.
 *
 * **The update.** Each update moves every agent with a goal towards it at
 * up to its archetype's speed, speeding up and slowing down at up to its
 * acceleration, and stops it once it is within its arrival radius;
 * the agents are updated in batches on the job pool, each agent from its
 * own state alone, so the same agents, goals and steps give the same state
 * whatever the number of workers. Lanes, flow fields, avoidance and the
 * levels of detail's effect on the update are later parts of the crowd;
 * here the lane and the level are state an agent carries.
 *
 * **Queries.** @ref agents_within finds the agents within a radius of a
 * point, in the order of their handles, so a query's answer does not depend
 * on where despawning moved them.
 *
 * Owned by the engine (@c engine::crowds, @c engine_services::crowds) and
 * updated by its @c crowd system in the scheduler's @c update stage, on game
 * time; Lua reaches it as the @c crowd table and game code through
 * @c <alpha/crowd.hpp>. Main-thread-only, but for the batches the update
 * hands the job pool.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct job_pool;
}

namespace runtime::crowd
{
    /** @brief What the agents of one kind share. Lengths in metres, times in seconds. */
    struct archetype
    {
        std::string name;
        /** @brief How much room an agent takes, for the queries and the avoidance to come. */
        float radius{0.3f};
        /** @brief The fastest it moves, in metres a second. */
        float max_speed{1.4f};
        /** @brief The fastest it speeds up or slows down, in metres a second per second. */
        float max_acceleration{4.0f};
        /** @brief How near its goal it stops. */
        float arrival_radius{0.5f};
    };

    /** @brief An archetype's index in the world, in the order they were added. */
    using archetype_id = std::uint32_t;

    /** @brief How finely an agent is simulated and shown, nearest first; set by game code here. */
    enum class detail_level : std::uint8_t
    {
        full = 0,
        reduced = 1,
        minimal = 2,
    };

    /** @brief An agent: its slot and the generation the slot had when it was spawned. */
    struct agent_handle
    {
        std::uint32_t slot{0};
        /** @brief 0 for no agent; a live slot's generation is never 0. */
        std::uint32_t generation{0};

        bool operator==(const agent_handle&) const = default;
        auto operator<=>(const agent_handle&) const = default;

        /** @brief The handle as one number, the generation in its high bits: how Lua holds it. */
        std::uint64_t packed() const noexcept
        {
            return (std::uint64_t{generation} << 32U) | slot;
        }

        static agent_handle unpacked(std::uint64_t value) noexcept
        {
            return agent_handle{static_cast<std::uint32_t>(value & 0xFFFFFFFFull),
                                static_cast<std::uint32_t>(value >> 32U)};
        }
    };

    /** @brief An agent's state as a query reads it. */
    struct agent_view
    {
        agent_handle handle;
        archetype_id archetype{0};
        core::math::dvec3 position{};
        core::math::vec3 velocity{};
        /** @brief Its goal; meaningful with @ref has_goal. */
        core::math::dvec3 goal{};
        bool has_goal{false};
        /** @brief Whether it reached its goal and stopped there. */
        bool arrived{false};
        /** @brief The lane it is on; @ref no_lane for none. */
        std::uint32_t lane{0};
        detail_level level{detail_level::full};
    };

    /** @brief The lane of an agent on none. */
    inline constexpr std::uint32_t no_lane = 0xFFFFFFFFu;

    /** @brief See the file notes. */
    struct ALPHA_API crowd_world
    {
        /** @brief Agents an update hands the job pool in one batch. */
        static constexpr std::size_t batch_size = 1024;

        crowd_world();
        ~crowd_world();

        crowd_world(const crowd_world&) = delete;
        crowd_world& operator=(const crowd_world&) = delete;
        crowd_world(crowd_world&&) = delete;
        crowd_world& operator=(crowd_world&&) = delete;

        /** @brief Adds @p kind, or replaces the archetype of its name (its agents keep it), and gives its id. */
        archetype_id add_archetype(const archetype& kind);

        /** @brief The id of the archetype named @p name, or @c std::nullopt. */
        std::optional<archetype_id> find_archetype(std::string_view name) const;

        /** @brief The archetype @p id names, or @c nullptr. */
        const archetype* archetype_of(archetype_id id) const;

        /** @brief The archetypes, in id order. */
        const std::vector<archetype>& archetypes() const noexcept;

        /** @brief Spawns an agent of @p kind at @p position, standing, with no goal; a null handle for no such
         * archetype. */
        agent_handle spawn(archetype_id kind, const core::math::dvec3& position);

        /** @brief Spawns an agent of @p kind at each of @p positions, in order. */
        std::vector<agent_handle> spawn(archetype_id kind, std::span<const core::math::dvec3> positions);

        /** @brief Despawns @p agent; false when it was already gone. */
        bool despawn(agent_handle agent);

        /** @brief Despawns every agent. */
        void clear();

        /** @brief Whether @p agent is alive. */
        bool alive(agent_handle agent) const noexcept;

        /** @brief How many agents live, of every archetype or of @p kind. */
        std::size_t count() const noexcept;
        std::size_t count(archetype_id kind) const;

        /** @brief Sends @p agent to @p goal; false when it is gone. */
        bool set_goal(agent_handle agent, const core::math::dvec3& goal);

        /** @brief Stops @p agent where it is and forgets its goal; false when it is gone. */
        bool clear_goal(agent_handle agent);

        /** @brief Moves @p agent to @p position, stopped, its goal kept; false when it is gone. */
        bool place(agent_handle agent, const core::math::dvec3& position);

        /** @brief Puts @p agent on @p lane (@ref no_lane for none); false when it is gone. */
        bool set_lane(agent_handle agent, std::uint32_t lane);

        /** @brief Gives @p agent the level of detail @p level; false when it is gone. */
        bool set_level(agent_handle agent, detail_level level);

        /** @brief @p agent's state, or @c std::nullopt when it is gone. */
        std::optional<agent_view> get(agent_handle agent) const;

        /**
         * @brief The agents within @p radius of @p center (their centres), of
         *        @p kind when it is given, in handle order.
         */
        std::vector<agent_handle> agents_within(const core::math::dvec3& center,
                                                double radius,
                                                std::optional<archetype_id> kind = std::nullopt) const;

        /** @brief Calls @p visit with each live agent's state, in the order of the packed arrays. */
        void each(const std::function<void(const agent_view&)>& visit) const;

        /**
         * @brief Moves every agent with a goal by @p delta_seconds (see the
         *        file notes), its batches on @p jobs when it is given, else
         *        on the calling thread.
         */
        void update(double delta_seconds, core::job_pool* jobs = nullptr);

        /** @brief How many updates have run. */
        std::uint64_t updates() const noexcept;

    private:
        struct impl;
        impl* m_impl;
    };
} // namespace runtime::crowd
