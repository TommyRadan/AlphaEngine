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
 * box around its points, each in its node's world pose and scale, and a
 * heightfield the surface of its node's terrain as physics collides with it,
 * its holes left out, at most 256 quads a side; a collider fitted to what its node draws takes those bounds, as physics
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
 * **Flying.** A @ref nav_volume_component makes the space in a box at its
 * node a navigation volume (assets/nav_volume.hpp: a sparse voxel octree of
 * the free space around the same colliders the mesh is built from), built
 * at the next update and again whenever the colliders in its box change;
 * with a baked volume whose signature still matches, the build takes it in
 * place of building. @ref world::find_flying_path finds a path through it,
 * over and around what is in the way, and a flying agent
 * (@ref agent_settings::flying) leaves the crowd and flies to its
 * destination along such a path at up to its speed, planning again when the
 * volume is built again; it does not steer around other agents.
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
 * **A streamed world.** Given the cells of a streamed world
 * (@ref world::set_cell_provider; the engine gives it the cells of the world
 * that owns the source scene, runtime/world_streaming.hpp), the mesh is
 * built from the source's colliders and those of every loaded cell's scenes,
 * over tiles planned on the cells' boxes as well as the source's geometry,
 * so the same tiles are planned whichever cells are loaded. A tile whose
 * centre lies in cells' boxes, one of each grid that holds it, belongs to
 * them and is in the mesh only while all of them are loaded: it is added as
 * they load, from the baked mesh while the bake's tile matches the geometry
 * (a tile on a border is baked from the cells on both sides, so while one
 * of them is out it is built), and removed as one of them unloads. An agent
 * on a removed tile leaves the crowd and stands
 * (@ref agent_state::on_unloaded_ground) until the tile returns; an agent
 * sent onto unloaded ground walks towards it and goes on as it loads. A
 * bake of a streamed world (the engine's @c --bake-navmesh) loads every cell
 * first, with the parts of the data layers that are in, so each tile is
 * baked from all the cells it reaches, and bakes the world's coarse graph
 * beside the tiles (@c assets::navmesh::coarse_graph): the regions its
 * cells make, the portals where the mesh crosses from one into another and
 * the cost of walking between two portals of a region.
 *
 * **Paths to unloaded ground.** A path to a destination on ground that is
 * not loaded is planned over the coarse graph first, from the portals the
 * loaded mesh reaches to those of the destination's region, then walked
 * over the loaded mesh as far as the farthest portal of that route it
 * reaches (every region on the way to it loaded):
 * @ref world::find_path gives the walked part and then the route's portals
 * and the destination, and @ref world::plan_path says how much of it is
 * walked (@ref path_result::detailed) and that it ends at unloaded ground.
 * An agent sent there walks to that portal and plans again as cells stream
 * in and out, so it goes on as the ground ahead loads and arrives once its
 * destination's cell has. Without a coarse graph (no bake, one of other
 * cells, or one made while some cells were out, which holds their tiles as
 * absent and no graph) such a path goes to the loaded ground nearest the
 * destination.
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
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/nav_volume.hpp>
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
        /**
         * @brief Whether it flies through a navigation volume (see the file notes) in place of walking the mesh:
         *        it leaves the crowd and follows a path through the free space of the volume it is in.
         */
        bool flying{false};
    };

    struct world;

    /** @brief One cell of a streamed world as the navigation mesh sees it (see the file notes). */
    struct streamed_cell
    {
        std::string name;
        /** @brief The box it covers, in world space. */
        core::math::dvec3 min{};
        core::math::dvec3 max{};
        /** @brief Whether its scenes are loaded; its tiles are in the mesh while it is. */
        bool loaded{false};
        /** @brief Its scenes while it is loaded (its own and its data layers' parts), whose colliders join the mesh. */
        std::vector<scene*> scenes;
    };

    /** @brief A path over the mesh and how it ends (@ref world::plan_path). */
    struct path_result
    {
        /** @brief The points an agent walks through; empty when no path joins the ends. */
        std::vector<core::math::dvec3> points;
        /**
         * @brief How many of @ref points, from the first, are walked over
         *        the loaded mesh; the rest are the portals of the coarse graph
         *        the path crosses beyond it and the destination, planned
         *        again as the cells there load.
         */
        std::size_t detailed{0};
        /** @brief Whether it reaches the destination, not only the ground nearest it. */
        bool complete{false};
        /**
         * @brief Whether the destination lies on ground of a cell that is not
         *        loaded: the path goes on past the loaded mesh as its coarse
         *        route (@ref detailed), or without one ends at the loaded
         *        ground nearest the destination.
         */
        bool ends_unloaded{false};
    };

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
        /**
         * @brief Whether it stands on ground of a streamed world's cell that
         *        is not loaded: out of the crowd, it waits there until the
         *        cell loads (see the file notes).
         */
        bool on_unloaded_ground{false};
        /** @brief A flying agent's path, in world space, and the point of it it flies to next. */
        std::vector<core::math::dvec3> flight_path;
        std::size_t flight_next{0};
    };

    /**
     * @brief Heap state owned by a @ref nav_volume_component, at a stable
     *        address the world keeps while the component moves in its pool.
     */
    struct volume_state
    {
        /** @brief Half the size of the box of space it covers, about its node, along the world's axes. */
        core::math::vec3 half_extents{10.0f, 10.0f, 10.0f};
        assets::nav_volume::build_settings settings;
        /** @brief The baked volume a build takes in place of building it while its signature matches. */
        std::shared_ptr<const assets::nav_volume::volume> baked;
        /** @brief The settings, the box or the bake changed since the world last built it. */
        bool dirty{true};
        /** @brief The volume's node; set while registered with a world. */
        node_handle owner;
        world* attached{nullptr};
        /** @brief The volume as the world built it, about @ref origin; empty until it is built. */
        assets::nav_volume::volume built;
        /** @brief The world position @ref built is relative to: the point of the 1024 m grid nearest the box. */
        core::math::dvec3 origin{};
        /** @brief How many times it was built, or taken from its bake. */
        std::uint64_t builds{0};
        /** @brief Whether the last build took the bake. */
        bool from_bake{false};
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
         *        type finds no path. In a streamed world, a destination on
         *        ground that is not loaded gives the path over the loaded mesh
         *        and then the coarse route beyond it (see the file notes and
         *        @ref plan_path).
         */
        std::vector<core::math::dvec3>
        find_path(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter = {}) const;

        /**
         * @brief The path from @p from to @p to, as @ref find_path finds
         *        it, and how it ends: in a streamed world, a destination on
         *        ground whose cell is not loaded gives the path over the
         *        loaded mesh to the farthest portal of its route over the
         *        coarse graph there, then the route's other portals and the
         *        destination (@ref path_result::detailed), or without a route
         *        the path to the loaded ground nearest it; either says so
         *        (@ref path_result::ends_unloaded).
         */
        path_result
        plan_path(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter = {}) const;

        /**
         * @brief Installs what gives the cells of the streamed world the
         *        source scene belongs to (an empty list for none), asked at
         *        every update; a change of the cells' names or boxes plans
         *        the mesh again (see the file notes). Empty for none.
         */
        void set_cell_provider(std::function<std::vector<streamed_cell>()> provider);

        /**
         * @brief Whether the mesh's tile under @p point is in the mesh: false
         *        only for a tile of a streamed world's cells one of which is
         *        not loaded (see the file notes).
         */
        bool tile_loaded(const core::math::dvec3& point) const;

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
         * @brief Triangles the updates have made or gathered to build tiles
         *        from: the terrains triangulated as they changed and the
         *        geometry gathered when a tile is to be built. An update that
         *        builds no tile and finds no terrain changed adds none.
         */
        std::uint64_t triangles_collected() const noexcept;

        /**
         * @brief Times a terrain's surface was triangulated for the mesh: once
         *        as it joins and again as its maps, an edit, its sizes or its
         *        place change.
         */
        std::uint64_t terrains_triangulated() const noexcept;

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

        /** @brief Adds the navigation volume @p volume of @p owner; it is built at the next update. */
        void add_volume(node& owner, volume_state& volume);

        /** @brief Removes the navigation volume @p volume; its flying agents stop. */
        void remove_volume(volume_state& volume);

        /** @brief Whether a navigation volume is built that holds @p point (any volume when it is not given). */
        bool volume_ready(const std::optional<core::math::dvec3>& point = std::nullopt) const;

        /**
         * @brief The path from @p from to @p to through the free space of the
         *        navigation volume that holds both (the first @p from, the last
         *        @p to), or empty when none holds both, either is in a blocked
         *        cell or no path joins them (see the file notes).
         */
        std::vector<core::math::dvec3> find_flying_path(const core::math::dvec3& from,
                                                        const core::math::dvec3& to) const;

        /**
         * @brief The navigation volume of @p owner's @ref nav_volume_component as it is now, built first if it is
         *        out of date, with its scene's path, for writing with @c assets::nav_volume::write_volume;
         *        @c std::nullopt when @p owner has no volume.
         */
        std::optional<assets::nav_volume::volume> bake_volume(const node& owner);

    private:
        // The drawing of draw_debug, in builds with the debug drawing.
        void draw_mesh() const;
        void draw_volumes() const;

        struct impl;
        std::unique_ptr<impl> m_impl;
    };
} // namespace runtime::navigation
