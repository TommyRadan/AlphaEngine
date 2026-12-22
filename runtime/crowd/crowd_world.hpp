// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd_world.hpp
 * @brief Mass crowds: thousands of agents kept as packed arrays outside the
 *        scene graph, each far cheaper than a node with components.
 *
 * **Agents.** An agent is a slot of the world's packed arrays — its
 * position (doubles), velocity, goal, lane, flow field, level of detail and
 * archetype — named by an @ref agent_handle, a slot and a generation, which
 * reads as gone once the agent is despawned, even after a later agent
 * reuses its slot. The arrays stay dense: despawning moves the last agent
 * into the hole, so an update walks one run of memory.
 *
 * **Archetypes.** An @ref archetype is what its agents share: a name, a
 * radius, the fastest they move and speed up, and how near a goal counts as
 * reached. Agents are spawned by archetype, one at a time or many at once.
 *
 * **Movement.** An agent goes one of three ways (@ref movement):
 * - to a goal (@ref crowd_world::set_goal), straight there;
 * - along a lane (@ref crowd_world::set_lane) of the world's
 *   @ref lane_network of splines, keeping to its own place across the
 *   lane's width, at up to the lane's speed limit, and at the lane's end on
 *   into one of the lanes its junction leads into, chosen by the agent's
 *   slot and how many lanes it has taken, or stopping there when none goes
 *   on; the lanes are made in code (@ref crowd_world::lanes) or by the
 *   @c crowd_lane_component nodes of the enabled scenes
 *   (@ref crowd_world::sync_lanes);
 * - down a flow field (@ref crowd_world::add_flow_field,
 *   @ref crowd_world::set_flow), one goal many agents share
 *   (flow_field.hpp), stopping within its arrival radius of it.
 *
 * Every way, it speeds up and slows down at up to its archetype's
 * acceleration and slows to stop where it is going.
 *
 * **Avoidance.** Each update hashes the agents into a grid over the ground
 * (XY) and pushes each one away from the neighbours nearer than their two
 * radii and the margin (@ref avoidance_settings); after the agents move, it
 * moves each overlapping pair apart by half their overlap each, over a few
 * passes, so agents keep their radii apart, moving or standing.
 *
 * **Levels of detail.** Each agent is simulated at a @ref detail_level,
 * which the world sets from its distance to the nearest viewer
 * (@ref crowd_world::set_viewers; the engine makes them the players' pawns,
 * else the active camera) by the distances of @ref lod_settings, with a
 * margin against flicker, or which game code sets itself with
 * @c automatic off:
 * - @c full: it moves every update and avoids its neighbours;
 * - @c reduced: it moves every @c reduced_interval updates by the time they
 *   let pass, without avoiding anyone (an obstacle to the full agents
 *   still);
 * - @c minimal: it moves every @c minimal_interval updates, and only along
 *   a lane, put on its spline at its place across it, at its speed; off a
 *   lane it holds where it is.
 *
 * The updates an agent of a level skips are spread by its slot, so a level's
 * agents do not all move on the same update.
 *
 * **Promotion.** An agent near a viewer can become a full node of the
 * active scene (@ref crowd_world::promote, or by the distances of
 * @ref promotion_settings): its archetype's prefab, or a plain node, with a
 * @c crowd_agent_component naming the agent, with the engine's physics a
 * @c nav_agent_component of its radius and speed sent where the agent was
 * going (its goal, its lane's end, its flow field's goal), and its
 * archetype's behaviour tree, whose blackboard holds that place under
 * @c crowd_goal. While promoted the agent follows its node, an obstacle to
 * the others; demoted (@ref crowd_world::demote), the node goes and the
 * agent takes up its node's place and velocity and goes on the way it went,
 * along its lane from where the node left it. An agent whose node went
 * another way (its scene unloaded) is a crowd agent again where the crowd
 * last saw the node.
 *
 * **The update.** The agents are updated in batches on the job pool, each
 * agent's new state made from the state every agent had before the update
 * (or the pass) alone, so the same agents, goals and steps give the same
 * state whatever the number of workers.
 *
 * **Queries.** @ref crowd_world::agents_within finds the agents within a
 * radius of a point, in the order of their handles, so a query's answer
 * does not depend on where despawning moved them.
 *
 * Owned by the engine (@c engine::crowds, @c engine_services::crowds) and
 * updated by its @c crowd system in the scheduler's @c update stage, on game
 * time; in tools builds it draws its lanes and flow fields
 * (@ref crowd_world::set_debug_draw). Lua reaches it as the @c crowd table
 * and game code through @c <alpha/crowd.hpp>. Main-thread-only, but for the
 * batches the update hands the job pool.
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
#include <runtime/crowd/flow_field.hpp>
#include <runtime/crowd/lane_network.hpp>

namespace core
{
    struct job_pool;
}
namespace rendering_engine
{
    struct render_world;
}
namespace runtime
{
    struct engine_services;
    struct node;
    struct scene_manager;
} // namespace runtime

namespace runtime::crowd
{
    /** @brief What the agents of one kind share. Lengths in metres, times in seconds. */
    struct archetype
    {
        std::string name;
        /** @brief How much room an agent takes: avoidance keeps two agents' radii apart. */
        float radius{0.3f};
        /** @brief The fastest it moves, in metres a second. */
        float max_speed{1.4f};
        /** @brief The fastest it speeds up or slows down, in metres a second per second. */
        float max_acceleration{4.0f};
        /** @brief How near its goal it stops. */
        float arrival_radius{0.5f};
        /** @brief The prefab a promoted agent is made from; empty for a plain node. */
        std::string promoted_prefab;
        /** @brief The behaviour tree a promoted agent runs; empty for none. */
        std::string promoted_tree;
    };

    /** @brief An archetype's index in the world, in the order they were added. */
    using archetype_id = std::uint32_t;

    /** @brief A flow field's id in the world. */
    using flow_id = std::uint32_t;

    /** @brief The flow field of an agent down none, and the id of no field. */
    inline constexpr flow_id no_flow = 0xFFFFFFFFu;

    /** @brief How finely an agent is simulated and shown, nearest first; set by game code here. */
    enum class detail_level : std::uint8_t
    {
        full = 0,
        reduced = 1,
        minimal = 2,
    };

    /** @brief Which way an agent goes (see the file notes). */
    enum class movement : std::uint8_t
    {
        /** @brief It stands, moved only by avoidance. */
        none = 0,
        goal = 1,
        lane = 2,
        flow = 3,
    };

    /** @brief How agents keep out of one another's way. */
    struct avoidance_settings
    {
        bool enabled{true};
        /** @brief The room kept between two agents' radii, in metres. */
        float margin{0.1f};
        /** @brief How hard a neighbour pushes, as a share of the agent's top speed at full overlap. */
        float strength{1.0f};
        /** @brief The passes that move overlapping agents apart after they move. */
        int iterations{4};
    };

    /** @brief How the world sets its agents' levels of detail, and how often each level moves. */
    struct lod_settings
    {
        /** @brief Whether the world sets the levels from the viewers; off, game code sets them. */
        bool automatic{true};
        /** @brief Whether the engine makes the viewers the players' pawns, else the active camera, every frame. */
        bool follow_players{true};
        /** @brief Beyond this distance from every viewer an agent is reduced, in metres. */
        float reduced_distance{40.0f};
        /** @brief Beyond this distance from every viewer an agent is minimal, in metres. */
        float minimal_distance{120.0f};
        /** @brief How much farther than a distance an agent must be to go to the farther level. */
        float margin{4.0f};
        /** @brief A reduced agent moves every this many updates. */
        int reduced_interval{4};
        /** @brief A minimal agent moves every this many updates. */
        int minimal_interval{16};
    };

    /** @brief When agents near a viewer become full nodes. */
    struct promotion_settings
    {
        /** @brief Whether the world promotes and demotes agents by their distance to the viewers. */
        bool automatic{false};
        /** @brief An agent within this distance of a viewer is promoted, in metres. */
        float promote_distance{12.0f};
        /** @brief A promoted agent beyond this distance from every viewer is demoted. */
        float demote_distance{16.0f};
        /** @brief The most agents promoted at once; the nearest go first. */
        std::size_t max_promoted{32};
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
        movement moving{movement::none};
        /** @brief Its goal; meaningful with @ref has_goal. */
        core::math::dvec3 goal{};
        bool has_goal{false};
        /** @brief Whether it reached its goal, its lane's last end or its flow field's goal, and stopped there. */
        bool arrived{false};
        /** @brief The lane it is on; @ref no_lane for none. */
        lane_id lane{no_lane};
        /** @brief How far along its lane it is. */
        double lane_distance{0.0};
        /** @brief The flow field it goes down; @ref no_flow for none. */
        flow_id flow{no_flow};
        detail_level level{detail_level::full};
        /** @brief Whether it is a full node now (@ref crowd_world::promote). */
        bool promoted{false};
        /** @brief How many times it has moved: an update of its level that ran it. */
        std::uint64_t steps{0};
    };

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
         * archetype. It lives until it is despawned, whatever scene its spawner belongs to. */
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

        /** @brief Sends @p agent straight to @p goal, off any lane or field; false when it is gone. */
        bool set_goal(agent_handle agent, const core::math::dvec3& goal);

        /** @brief Stops @p agent where it is, off any goal, lane or field; false when it is gone. */
        bool clear_goal(agent_handle agent);

        /** @brief Moves @p agent to @p position, stopped, going on the way it went; false when it is gone. */
        bool place(agent_handle agent, const core::math::dvec3& position);

        /**
         * @brief Puts @p agent on @p lane where the lane passes nearest it,
         *        to follow it; @ref no_lane stops it. False when it is gone
         *        or @p lane is no lane.
         */
        bool set_lane(agent_handle agent, lane_id lane);

        /**
         * @brief Sends @p agent down the flow field @p flow; @ref no_flow
         *        stops it. False when it is gone or @p flow is no field.
         */
        bool set_flow(agent_handle agent, flow_id flow);

        /**
         * @brief Gives @p agent the level of detail @p level, which the
         *        world's automatic levels set again at the next update;
         *        false when it is gone.
         */
        bool set_level(agent_handle agent, detail_level level);

        /** @brief How the levels of detail are set, and how often each moves. */
        void set_lod(const lod_settings& settings);
        const lod_settings& lod() const noexcept;

        /** @brief The places the levels of detail and the promotion measure from: the players, the camera. */
        void set_viewers(std::vector<core::math::dvec3> viewers);
        const std::vector<core::math::dvec3>& viewers() const noexcept;

        /**
         * @brief Hands the world the engine it promotes agents into: the
         *        active scene of @p services' scenes, its asset database for
         *        the behaviour trees. Null promotes nothing.
         */
        void set_services(const engine_services* services) noexcept;

        /** @brief When agents are promoted and demoted by distance. */
        void set_promotion(const promotion_settings& settings);
        const promotion_settings& promotion() const noexcept;

        /**
         * @brief Makes @p agent a full node of the active scene (see the file
         *        notes) and gives it, or @c nullptr when the agent is gone,
         *        already promoted, or there is no scene to put it in.
         */
        node* promote(agent_handle agent);

        /** @brief Hands @p agent back to the crowd from its node (see the file notes); false when it was not promoted.
         */
        bool demote(agent_handle agent);

        /** @brief The node @p agent is promoted to, or @c nullptr. */
        node* promoted_node(agent_handle agent) const;

        /** @brief How many agents are promoted. */
        std::size_t promoted_count() const noexcept;

        /**
         * @brief Sets the levels of detail from the viewers, promotes and
         *        demotes agents by distance (each when automatic), and takes
         *        each promoted agent's place from its node: the main-thread
         *        part of the engine's @c crowd system, before @ref update.
         */
        void update_levels();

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
         * @brief The lanes agents follow; an agent on a lane removed through
         *        them stops where it is at the next update.
         */
        lane_network& lanes() noexcept;
        const lane_network& lanes() const noexcept;

        /**
         * @brief Makes the lanes of the effectively active
         *        @c crowd_lane_component nodes of @p scenes' enabled scenes
         *        part of the network: a lane added for a new node, changed
         *        when its node's points, width, speed limit or pose changed,
         *        removed when its node went or was disabled.
         */
        void sync_lanes(scene_manager& scenes);

        /** @brief Removes @p lane, and its agents stop where they are; false when it is no lane. */
        bool remove_lane(lane_id lane);

        /** @brief The lane @p owner's @c crowd_lane_component made, or @ref no_lane. */
        lane_id lane_of(const node& owner) const;

        /** @brief Adds @p field and gives its id. */
        flow_id add_flow_field(flow_field field);

        /** @brief Removes @p flow; its agents stop where they are. False when it is no field. */
        bool remove_flow_field(flow_id flow);

        /** @brief The field @p flow names, or @c nullptr. */
        const flow_field* flow_field_of(flow_id flow) const;

        /** @brief How agents avoid one another. */
        void set_avoidance(const avoidance_settings& settings);
        const avoidance_settings& avoidance() const noexcept;

        /**
         * @brief Moves every agent by @p delta_seconds (see the file notes),
         *        its batches on @p jobs when it is given, else on the calling
         *        thread.
         */
        void update(double delta_seconds, core::job_pool* jobs = nullptr);

        /** @brief How many updates have run. */
        std::uint64_t updates() const noexcept;

        /** @brief Whether @ref draw_debug draws the lanes and flow fields (tools builds). */
        void set_debug_draw(bool enabled) noexcept;
        bool debug_draw() const noexcept;

        /**
         * @brief Draws the lanes, their junctions, the flow fields and the
         *        levels of detail's bands (a ring around each viewer where
         *        each farther level begins, and a mark over each agent in its
         *        level's colour) into @p target, when asked to.
         */
        void draw_debug(rendering_engine::render_world& target) const;

    private:
        struct impl;
        impl* m_impl;
    };
} // namespace runtime::crowd
