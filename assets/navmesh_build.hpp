// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navmesh_build.hpp
 * @brief Builds the tiles of a navigation mesh from triangles with Recast:
 *        the CPU half of navigation, with no scene or runtime dependency, so
 *        the runtime and a tool build tiles the same way.
 *
 * A navigation mesh is tiled: the walkable area of the geometry's bounds
 * is cut into square tiles of @ref build_settings::tile_size cells on the
 * ground plane, and each tile is built on its own (@ref build_tile) into
 * the Detour tile data a @c dtNavMesh takes (runtime/navigation), so a
 * change to part of a level rebuilds only the tiles it touches. Input and
 * output are in the engine's coordinates (+Z up); Recast and Detour work
 * with +Y up, and this file is where the two meet (@ref to_recast,
 * @ref from_recast).
 *
 * **Areas.** Every walkable polygon is of an area, Recast's area id: the
 * ground no volume marks is of @ref default_area, and an @ref area_volume
 * marks the walkable ground inside it as its own area (Recast's
 * @c rcMarkConvexPolyArea), as an @ref off_mesh_link carries one. Each area
 * gives its polygons the flags @ref input_geometry::area_flags names, which
 * a query filter includes or excludes; what an area costs to cross is the
 * query's (runtime/navigation).
 *
 * Built with the engine's physics (@c ALPHA_WITH_PHYSICS), whose colliders
 * a navigation mesh is built from. Thread-safe: a build touches only what
 * it is handed.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace assets::navmesh
{
    /** @brief The area of walkable ground no volume marks: Recast's @c RC_WALKABLE_AREA. */
    inline constexpr std::uint8_t default_area = 63;

    /** @brief The highest area id a game names; its areas run from 1 up to this (0 is unwalkable). */
    inline constexpr std::uint8_t max_named_area = 62;

    /** @brief The flag of walking, which every area has unless it names its own. */
    inline constexpr std::uint16_t walk_flag = 0x01;

    /** @brief How many area ids there are, Recast's 64. */
    inline constexpr std::size_t area_count = 64;

    /** @brief The flags of each area when no area names its own: @ref walk_flag for every walkable one. */
    constexpr std::array<std::uint16_t, area_count> default_area_flags() noexcept
    {
        std::array<std::uint16_t, area_count> flags{};
        for (std::size_t area = 1; area < area_count; ++area)
        {
            flags[area] = walk_flag;
        }
        return flags;
    }

    /**
     * @brief How a navigation mesh is built: the agent it is built for and
     *        the resolution of the voxels Recast rasterises the geometry into.
     *
     * Lengths are in metres, the slope in degrees from level.
     */
    struct build_settings
    {
        /** @brief Horizontal size of a voxel; smaller is finer and slower. */
        float cell_size{0.2f};
        /** @brief Vertical size of a voxel. */
        float cell_height{0.1f};
        /** @brief Height of the agent: the clearance a walkable area needs above it. */
        float agent_height{1.8f};
        /** @brief Radius of the agent: how far the mesh keeps from walls. */
        float agent_radius{0.4f};
        /** @brief Highest ledge the agent steps up. */
        float agent_max_climb{0.4f};
        /** @brief Steepest slope the agent walks, in degrees. */
        float agent_max_slope{45.0f};
        /** @brief Side of a tile, in cells. */
        int tile_size{48};
        /** @brief Smallest island of walkable area kept, in cells along a side. */
        float region_min_size{4.0f};
        /** @brief Regions smaller than this, in cells along a side, merge into a neighbour. */
        float region_merge_size{20.0f};
        /** @brief Longest edge of a polygon along a border, in metres; 0 for no limit. */
        float edge_max_length{12.0f};
        /** @brief Furthest a simplified border may stray from the voxels, in cells. */
        float edge_max_error{1.3f};
        /** @brief Spacing of the height samples of the detail mesh, in cells. */
        float detail_sample_distance{6.0f};
        /** @brief Furthest the detail mesh may stray from the samples, in cell heights. */
        float detail_sample_max_error{1.0f};
    };

    /**
     * @brief A link the agent takes between two points the walkable area
     *        does not join (a jump down, a ladder, a gap): Detour's off-mesh
     *        connection.
     */
    struct off_mesh_link
    {
        /** @brief Where the link starts, on or near the walkable area. */
        core::math::vec3 start{};
        /** @brief Where it ends. */
        core::math::vec3 end{};
        /** @brief How far from @ref start and @ref end an agent may be to take it. */
        float radius{0.5f};
        /** @brief Whether it is taken from @ref end to @ref start too. */
        bool bidirectional{true};
        /** @brief The area it is of (see the file notes). */
        std::uint8_t area{default_area};
    };

    /**
     * @brief A volume that makes the walkable ground inside it an area of its
     *        own: a convex polygon on the ground plane between two heights.
     */
    struct area_volume
    {
        /** @brief The corners of a convex polygon, in order either way round; their heights are ignored. */
        std::vector<core::math::vec3> footprint;
        /** @brief The heights the volume spans. */
        float min_z{0.0f};
        float max_z{0.0f};
        /** @brief The area the ground inside it becomes, 1 to @ref max_named_area or @ref default_area. */
        std::uint8_t area{default_area};
    };

    /** @brief The triangles a navigation mesh is built from, and its links, in the engine's coordinates. */
    struct ALPHA_API input_geometry
    {
        std::vector<core::math::vec3> vertices;
        /** @brief Three indices into @ref vertices per triangle, counter-clockwise seen from its front. */
        std::vector<std::uint32_t> indices;
        std::vector<off_mesh_link> links;
        /** @brief The volumes that mark areas, later ones over earlier ones where they overlap. */
        std::vector<area_volume> volumes;
        /** @brief The flags each area's polygons and links carry, by area id. */
        std::array<std::uint16_t, area_count> area_flags = default_area_flags();

        /** @brief Adds the triangle @p a, @p b, @p c (counter-clockwise seen from its front). */
        void add_triangle(const core::math::vec3& a, const core::math::vec3& b, const core::math::vec3& c);

        /** @brief The box around every vertex and link end (not the volumes); an empty box at the origin for none. */
        core::math::aabb bounds() const;

        /** @brief Whether there is no triangle. */
        bool empty() const noexcept
        {
            return indices.empty();
        }
    };

    /**
     * @brief How a navigation mesh over some bounds is cut into tiles, and
     *        the sizes of its Detour mesh.
     */
    struct tiling
    {
        /** @brief The bounds the tiles cover, in the engine's coordinates. */
        core::math::aabb bounds{};
        /** @brief The tiles' origin, in Recast's coordinates (+Y up). */
        std::array<float, 3> origin{};
        /** @brief Side of a tile, in metres. */
        float tile_width{0.0f};
        /** @brief Tiles along Recast's X and Z. */
        int tiles_x{0};
        int tiles_z{0};
        /** @brief The most tiles and the most polygons per tile the Detour mesh holds. */
        int max_tiles{0};
        int max_polys_per_tile{0};
    };

    /** @brief A tile by its column along Recast's X and row along Recast's Z. */
    struct tile_coordinate
    {
        int x{0};
        int z{0};

        bool operator==(const tile_coordinate&) const = default;
    };

    /** @brief The index of the tile @p x, @p z in a list of @p layout's tiles, row by row. */
    inline std::size_t tile_index(const tiling& layout, int x, int z) noexcept
    {
        return static_cast<std::size_t>(z) * static_cast<std::size_t>(layout.tiles_x) + static_cast<std::size_t>(x);
    }

    /** @brief @p point in Recast's coordinates: (x, z, -y). */
    inline std::array<float, 3> to_recast(const core::math::vec3& point) noexcept
    {
        return {point.x, point.z, -point.y};
    }

    /** @brief The engine's point of Recast's @p point: (x, -z, y). */
    inline core::math::vec3 from_recast(const float* point) noexcept
    {
        return core::math::vec3{point[0], -point[2], point[1]};
    }

    /**
     * @brief The tiles that cover @p bounds (the geometry's) for
     *        @p settings, grown by a tile all round so geometry that moves
     *        a little later still has tiles to land in.
     */
    ALPHA_API tiling plan_tiles(const core::math::aabb& bounds, const build_settings& settings);

    /** @brief The tiles of @p layout that @p box (engine coordinates) touches. */
    ALPHA_API std::vector<tile_coordinate> tiles_touching(const tiling& layout, const core::math::aabb& box);

    /**
     * @brief Builds the tile @p tile of @p layout from @p geometry: the
     *        Detour tile data of its walkable area and of the links that
     *        start in it, or an empty vector when the tile has no walkable
     *        area. On a failure of Recast's (out of memory) the result is
     *        empty too, with @p error set when non-null.
     */
    ALPHA_API std::vector<std::byte> build_tile(const input_geometry& geometry,
                                                const build_settings& settings,
                                                const tiling& layout,
                                                tile_coordinate tile,
                                                std::string* error = nullptr);

    /**
     * @brief The signature of what @ref build_tile reads for each tile of
     *        @p layout: a hash of the triangles that reach into the tile's
     *        bounds grown by its border, of the links that start there and
     *        of the volumes that reach there, with the areas' flags where
     *        they are not @ref default_area_flags, indexed by @ref tile_index. Two geometries with the same
     *        signature for a tile build the same tile from the same
     *        settings and layout, whatever order their triangles are in, so
     *        a baked tile (assets/navmesh_data.hpp) is reused while its
     *        signature holds.
     */
    ALPHA_API std::vector<std::uint64_t>
    tile_signatures(const input_geometry& geometry, const build_settings& settings, const tiling& layout);
} // namespace assets::navmesh
