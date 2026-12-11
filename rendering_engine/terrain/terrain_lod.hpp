// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_lod.hpp
 * @brief A terrain's quadtree and the tiles it is drawn with from a viewer:
 *        each tile the same grid of quads, finer near the viewer.
 *
 * Device-free: a @c terrain_renderer (terrain_renderer.hpp) builds and
 * draws the tiles @ref select_terrain_tiles picks, and the unit tests check
 * the picking alone.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /**
     * @brief A node of a terrain's quadtree: its level (0 the root, which
     *        covers the whole terrain) and its column and row among the
     *        2^level × 2^level nodes of that level, counted from the
     *        terrain's -X, -Y corner.
     */
    struct terrain_tile_key
    {
        uint32_t level{0};
        uint32_t x{0};
        uint32_t y{0};

        /** @brief The key as one number, unique for levels below 32 and columns and rows below 2^28. */
        constexpr uint64_t packed() const noexcept
        {
            return (static_cast<uint64_t>(level) << 56u) | (static_cast<uint64_t>(x) << 28u) | y;
        }

        friend constexpr bool operator==(const terrain_tile_key&, const terrain_tile_key&) = default;
    };

    /**
     * @brief How much further than its distance to split a node split in the
     *        previous selection stays split (@ref select_terrain_tiles), so a
     *        viewer at the threshold does not make its tiles switch every
     *        frame.
     */
    inline constexpr float terrain_lod_hysteresis = 1.25f;

    /** @brief The quads along each side of every terrain tile, at every level. */
    inline constexpr uint32_t terrain_tile_quads = 64;

    /**
     * @brief A terrain's quadtree: how deep it goes and the range of heights
     *        under each node.
     *
     * Its leaves are drawn with about one quad per heightmap cell: the depth
     * is the smallest at which @c tile_quads quads per leaf reach the
     * heightmap's resolution, so a 1025² heightmap with 64 quads per tile
     * has 16 × 16 leaves (depth 4). Every node keeps the lowest and highest
     * height of the heightmap samples it covers, which bound its tiles for
     * the selection and size their skirts.
     */
    class ALPHA_API terrain_quadtree
    {
    public:
        /** @brief An empty tree: it selects nothing. */
        terrain_quadtree() = default;

        /** @brief The tree over @p field, with @p tile_quads quads along each side of a tile. */
        terrain_quadtree(const assets::terrain_heightfield& field, uint32_t tile_quads = terrain_tile_quads);

        /** @brief Whether the tree was built over no valid heightfield. */
        bool empty() const noexcept
        {
            return m_ranges.empty();
        }

        /** @brief The level of the leaves; 0 when the root is the only tile. */
        uint32_t depth() const noexcept
        {
            return m_depth;
        }

        /** @brief The terrain's side, in metres. */
        float size() const noexcept
        {
            return m_size;
        }

        /** @brief The side of a tile at @p level, in metres. */
        float tile_extent(uint32_t level) const noexcept;

        /** @brief The lowest and highest height under @p key, in metres; (0, 0) for a key outside the tree. */
        std::pair<float, float> height_range(const terrain_tile_key& key) const noexcept;

        /** @brief The box of @p key in the terrain's space: its square, from its lowest height to its highest. */
        core::math::aabb bounds(const terrain_tile_key& key) const noexcept;

        /**
         * @brief The tile @p key is drawn as (assets::build_terrain_tile):
         *        its square at the tree's quads per side, with a skirt as deep
         *        as its height range (and a hundredth of its side), which
         *        covers any crack against a neighbour drawn at another level,
         *        on every edge but those along the terrain's border that it
         *        shares with no other terrain
         *        (assets::terrain_heightfield::joined_edges).
         */
        assets::terrain_tile tile(const terrain_tile_key& key) const noexcept;

        /**
         * @brief Takes the height ranges over @p samples, a rectangle of the
         *        heightmap's samples, again from @p field: the heightfield
         *        the tree was built over, its heightmap edited in place
         *        since. The leaves over them, and their ancestors, change.
         */
        void refresh(const assets::terrain_heightfield& field, const assets::terrain_rect& samples);

        /**
         * @brief Whether the square of @p key reaches any of @p samples, a
         *        rectangle of the samples of a heightmap @p resolution
         *        samples across, a sample on its border included.
         */
        bool
        covers(const terrain_tile_key& key, const assets::terrain_rect& samples, uint32_t resolution) const noexcept;

    private:
        // The range of the leaf (x, y), from the samples it covers.
        std::pair<float, float> leaf_range(const assets::terrain_heightfield& field, uint32_t x, uint32_t y) const;

        // Each level's node ranges, row-major from the -X, -Y corner.
        std::vector<std::vector<std::pair<float, float>>> m_ranges;
        float m_size{0.0f};
        // The terrain's edges it shares with another (assets::terrain_heightfield::joined_edges).
        uint8_t m_joined_edges{0};
        uint32_t m_depth{0};
        uint32_t m_tile_quads{terrain_tile_quads};
    };

    /** @brief The tiles a terrain is drawn with from one viewer, and what the next selection takes from it. */
    struct terrain_selection
    {
        /** @brief The tiles, which cover the terrain once, in a depth-first order of the tree. */
        std::vector<terrain_tile_key> tiles;

        /** @brief The nodes split into their children (@ref terrain_tile_key::packed), sorted. */
        std::vector<uint64_t> split;
    };

    /**
     * @brief The tiles @p tree is drawn with from @p viewer, in the
     *        terrain's space.
     *
     * From the root down, a node is split into its four children while its
     * box (@ref terrain_quadtree::bounds) lies nearer the viewer than
     * @p lod_distance times its side, or, for a node in
     * @p previously_split (the @c split of the last selection),
     * @ref terrain_lod_hysteresis times that; a leaf, or a node left whole,
     * is a tile. So each tile is drawn with its quads about as large on the
     * screen as the others, whatever its distance: a larger @p lod_distance
     * draws finer tiles further out, at more draws. An empty tree selects
     * nothing.
     */
    ALPHA_API terrain_selection select_terrain_tiles(const terrain_quadtree& tree,
                                                     const core::math::vec3& viewer,
                                                     float lod_distance,
                                                     std::span<const uint64_t> previously_split = {});
} // namespace rendering_engine
