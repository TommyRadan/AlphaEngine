// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navigation_world.hpp
 * @brief Navigation: a tiled navigation mesh built from a scene's
 *        colliders, path queries over it, and a crowd of agents steered
 *        along it (Recast, Detour and DetourCrowd).
 *
 * **The mesh.** A scene gets a navigation mesh from a @ref
 * navmesh_component on one of its nodes, which names the agent the mesh is
 * built for (@c assets::navmesh::build_settings). The mesh is built from
 * the scene's colliders (@c collider_component) — every one that is not a
 * trigger, on an effectively active node, and not on a node that a dynamic
 * rigidbody, a character controller or a navigation agent moves — and from
 * its links (@ref nav_link_component), at the first update after the
 * component attaches, so a scene file is whole by then. A box is the box, a
 * sphere or a capsule an eight-sided prism around it and a convex hull the
 * box around its points, each in its node's world pose and scale; a
 * collider fitted to what its node draws takes those bounds, as physics
 * does. The mesh is tiled (@c assets::navmesh::plan_tiles): when a collider
 * or a link moves, appears or goes (a door that closes is a collider whose
 * node is enabled), only the tiles it touched and touches are built again,
 * at most @ref world::max_tile_rebuilds_per_update an update, and every
 * agent with a destination plans its path again over them.
 *
 * **Baking.** @ref bake gives the mesh as tiles a game ships
 * (assets/navmesh_data.hpp), each with the signature of the geometry it
 * was built from; a @ref navmesh_component that names a baked mesh hands it
 * to @ref set_source, and the full build takes each baked tile whose
 * signature still matches in place of building it, so a scene whose
 * colliders are where they were baked starts with no Recast work. A tile
 * whose geometry differs, or every tile of a mesh baked with other
 * settings or over other bounds, is built as without a bake.
 *
 * **Areas and filters.** The ground a @ref nav_area_component's volume
 * covers is of its area, as a @ref nav_link_component is of its own; the
 * areas, what each costs to cross and the flags each one's polygons carry
 * are the @c navigation settings section's (@ref set_areas,
 * runtime/navigation/navigation_settings.hpp), and changing them builds the
 * mesh again. A query or an agent takes a @ref query_filter: the agent type
 * whose mesh it walks, the flags it keeps or leaves out and the costs it
 * puts on areas in place of the settings' — a road taken over a shorter
 * swamp, a door a dog may not pass.
 *
 * **Agent types.** The mesh is built for the agent the
 * @ref navmesh_component names and once more for each agent type of the
 * settings (@ref set_agent_types), from the same geometry, with that type's
 * sizes, so a small agent walks where a large one does not fit. A bake holds
 * the first mesh; the others are built as the scene's mesh is.
 *
 * **Queries** (@ref world::find_path, @ref world::nearest_point,
 * @ref world::raycast, @ref world::sample_points) take and give points in
 * world space, snapped to the mesh within @ref world::query_extents.
 *
 * **Agents.** A @ref nav_agent_component makes its node an agent of the
 * crowd once the mesh is built: given a destination, it walks the path
 * there at up to its speed, steering around the other agents, and its node
 * is placed where the crowd puts it every update. It stops within its
 * radius of the destination.
 *
 * **Debug drawing.** In tools builds, @ref world::set_debug_draw draws the
 * mesh's polygon edges, its links and each agent's path to its
 * destination through the debug-draw functions.
 *
 * Owned by the engine (@c engine::navigation, @c engine_services::navigation)
 * with the engine's physics, and updated by a system of the scheduler's
 * @c update stage after the scenes' updates. Main-thread-only.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/navmesh_build.hpp>
#include <assets/navmesh_data.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/navigation/navigation_settings.hpp>
#include <runtime/node_handle.hpp>

namespace assets
{
    class derived_data_cache;
} // namespace assets

namespace runtime
{
    struct node;
    struct scene;
} // namespace runtime

namespace runtime::navigation
{
    /**
     * @brief Which polygons a query or an agent walks, and what each area
     *        costs it (see the file notes). The default walks the mesh of the
     *        @ref navmesh_component's agent, every polygon, at the settings'
     *        costs.
     */
    struct query_filter
    {
        /** @brief The agent type whose mesh it walks; empty for the mesh component's agent. */
        std::string agent_type;
        /** @brief The flags of which a polygon must carry one; empty for the agent type's, or every flag. */
        std::vector<std::string> include;
        /** @brief The flags whose polygons it leaves out, besides the agent type's. */
        std::vector<std::string> exclude;
        /** @brief Each area named and the cost it puts on it in place of the settings'. */
        std::vector<std::pair<std::string, float>> costs;

        bool operator==(const query_filter&) const = default;
    };

    /** @brief How an agent of the crowd moves. */
    struct agent_settings
    {
        /** @brief Radius of the agent, for avoiding the others. */
        float radius{0.4f};
        /** @brief Height of the agent. */
        float height{1.8f};
        /** @brief Fastest it walks, in metres a second. */
        float max_speed{3.5f};
        /** @brief Fastest it speeds up or slows down, in metres a second per second. */
        float max_acceleration{8.0f};
        /** @brief Whether it steers around the other agents and keeps apart from them. */
        bool avoid_others{true};
        /** @brief The mesh it walks and the polygons and costs its paths take. */
        query_filter filter;
    };

    struct world;

    /**
     * @brief Heap state owned by a @ref nav_agent_component, at a stable
     *        address the world keeps while the component moves in its pool.
     */
    struct agent_state
    {
        agent_settings settings;
        /** @brief Where the agent is asked to go, in doubles; valid with @ref has_destination. */
        core::math::dvec3 destination{};
        bool has_destination{false};
        /** @brief How many times a destination was set or the agent stopped. */
        std::uint64_t destination_changes{0};
        /** @brief A destination asked for since the world last read it. */
        bool destination_dirty{false};
        /** @brief The settings changed since the world last read them. */
        bool settings_dirty{false};
        /** @brief Whether the agent reached its destination (within its radius). */
        bool arrived{false};
        /** @brief The velocity the crowd gave it at the last update. */
        core::math::vec3 velocity{};
        /** @brief The node's effective-active state. */
        bool active{true};
        /** @brief The agent's node; set while registered with a world. */
        node_handle owner;
        world* attached{nullptr};
        /** @brief The agent's index in the crowd; -1 while not in it. */
        int crowd_index{-1};
        /** @brief The mesh whose crowd it is in; meaningful while @ref crowd_index is not -1. */
        int layer{-1};
    };

    /** @brief See the file notes. */
    struct ALPHA_API world
    {
        /** @brief Tiles built again at most per update after the geometry changes. */
        static constexpr int max_tile_rebuilds_per_update = 16;

        /** @brief The most agents the crowd holds. */
        static constexpr int max_agents = 256;

        world();
        ~world();

        world(const world&) = delete;
        world& operator=(const world&) = delete;
        world(world&&) = delete;
        world& operator=(world&&) = delete;

        /** @brief The grid @ref origin_near snaps to, in metres. */
        static constexpr double origin_grid = 1024.0;

        /**
         * @brief The point of the @ref origin_grid nearest @p point along X
         *        and Y, at height 0: the origin a mesh around @p point is
         *        built about, zero for a mesh near the world's origin.
         */
        static core::math::dvec3 origin_near(const core::math::dvec3& point) noexcept;

        /**
         * @brief Builds the navigation mesh of @p source with @p settings at
         *        the next update, in place of any other; what a
         *        @ref navmesh_component asks for as it attaches. The tiles of
         *        @p baked whose signatures match the geometry are taken in
         *        place of building them (see the file notes).
         *
         * Recast and Detour work in floats: the mesh is built, and its
         * tiles baked, relative to @p origin, a world position in doubles,
         * so a mesh far from the world's origin keeps the float's precision
         * near @p origin. The queries and the agents take and give world
         * positions in doubles.
         */
        void set_source(scene& source,
                        const assets::navmesh::build_settings& settings,
                        std::shared_ptr<const assets::navmesh::baked_mesh> baked = nullptr,
                        const core::math::dvec3& origin = {});

        /** @brief The world position the mesh is built relative to (see @ref set_source). */
        const core::math::dvec3& origin() const noexcept;

        /** @brief Drops the navigation mesh when it is @p source's; the agents leave the crowd. */
        void clear_source(const scene& source);

        /** @brief The scene the mesh is built from, or @c nullptr. */
        scene* source() const noexcept;

        /** @brief The settings the mesh is built with. */
        const assets::navmesh::build_settings& settings() const noexcept;

        /**
         * @brief Replaces the areas, their costs and their flags (see the file
         *        notes); a built mesh is built again with them at the next
         *        update.
         */
        void set_areas(const area_table& areas);

        /** @brief The areas the mesh is built and queried with. */
        const area_table& areas() const noexcept;

        /**
         * @brief Replaces the agent types that get a mesh of their own (see
         *        the file notes); a built mesh is built again with them at the
         *        next update.
         */
        void set_agent_types(std::vector<agent_type> types);

        /** @brief The agent types besides the mesh component's agent. */
        const std::vector<agent_type>& agent_types() const noexcept;

        /** @brief Whether a navigation mesh is built. */
        bool ready() const noexcept;

        /** @brief Whether the mesh of the agent type @p type is built (empty for the mesh component's agent). */
        bool ready(std::string_view type) const noexcept;

        /** @brief Builds the whole mesh again now, from the source's geometry as it is. */
        bool rebuild();

        /**
         * @brief Builds the mesh when one was asked for, the tiles the
         *        geometry's changes touched, then steps the crowd by
         *        @p delta_seconds and places the agents' nodes.
         */
        void update(float delta_seconds);

        /**
         * @brief The path from @p from to @p to over the mesh, as the points
         *        an agent walks through (the first near @p from, the last
         *        near @p to), or empty when either is off the mesh or no path
         *        joins them. A path that cannot reach @p to ends as close to
         *        it as the mesh gets. It walks the polygons @p filter keeps,
         *        cheapest by the costs it gives the areas; an unknown agent
         *        type finds no path.
         */
        std::vector<core::math::dvec3>
        find_path(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter = {}) const;

        /**
         * @brief The point of the mesh nearest @p point within @ref query_extents, on a polygon @p filter keeps, or
         *        @c std::nullopt.
         */
        std::optional<core::math::dvec3> nearest_point(const core::math::dvec3& point,
                                                       const query_filter& filter = {}) const;

        /**
         * @brief Walks the mesh's surface from @p from towards @p to: the
         *        point where it meets the mesh's edge (a wall) or a polygon
         *        @p filter leaves out, or @c std::nullopt when it reaches
         *        @p to unblocked (or @p from is off the mesh).
         */
        std::optional<core::math::dvec3>
        raycast(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter = {}) const;

        /**
         * @brief Up to @p count points of the mesh within @p radius metres of
         *        @p center, measured across the ground, reachable over the
         *        mesh within the circle from the point of it nearest
         *        @p center: drawn evenly over the circle's area from @p seed,
         *        so the same seed over the same mesh draws the same points,
         *        however large its polygons. Fewer, or none, when little of
         *        the circle is on the mesh (or @p center is off it).
         */
        std::vector<core::math::dvec3>
        sample_points(const core::math::dvec3& center, float radius, int count, std::uint32_t seed) const;

        /** @brief How far around a point, in world space, a query looks for the mesh. */
        core::math::vec3 query_extents() const noexcept;

        /** @brief The tiles the mesh holds (the mesh component's agent's). */
        std::size_t tile_count() const noexcept;

        /**
         * @brief Tiles built since the mesh was first built, of every agent type's mesh (a full build counts every
         *        tile it builds).
         */
        std::uint64_t tiles_built() const noexcept;

        /** @brief Tiles taken from a baked mesh in place of building them. */
        std::uint64_t tiles_loaded() const noexcept;

        /** @brief Tiles a full build took from the derived data cache in place of building them. */
        std::uint64_t tiles_cached() const noexcept;

        /**
         * @brief Installs the derived data cache (assets/derived_data_cache.hpp)
         *        a full build keeps its tiles in (@c nullptr for none), each by
         *        its signature (@c assets::navmesh::tile_signatures), the build
         *        settings and the tiling, so a tile whose geometry did not
         *        change is built once. The engine installs its own in tools
         *        builds; it must outlive its use here.
         */
        void set_derived_data_cache(assets::derived_data_cache* cache) noexcept;

        /**
         * @brief The mesh baked as the source's geometry is now: every change
         *        since the last update built first, and the mesh planned
         *        again when the geometry's bounds moved, so a load of it
         *        plans the same tiles. @c std::nullopt without a source or
         *        when the source has no geometry. Write it with
         *        @c assets::navmesh::write_baked_mesh.
         */
        std::optional<assets::navmesh::baked_mesh> bake();

        /**
         * @brief Draws the mesh, its links and the agents' paths in tools builds, each area's polygons in a colour
         *        of their own (see the file notes).
         */
        void set_debug_draw(bool enabled) noexcept;

        bool debug_draw() const noexcept;

        /** @brief Records the debug drawing of this frame; nothing outside tools builds or when it is off. */
        void draw_debug() const;

        /** @brief Adds the agent @p agent of @p owner; it joins the crowd once the mesh is built. */
        void add_agent(node& owner, agent_state& agent);

        /** @brief Removes the agent @p agent from the crowd and the world. */
        void remove_agent(agent_state& agent);

    private:
        // The drawing of draw_debug, in builds with the debug drawing.
        void draw_mesh() const;

        struct impl;
        std::unique_ptr<impl> m_impl;
    };
} // namespace runtime::navigation
