// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scatter.hpp
 * @brief Procedural placement: the rules that scatter copies of a mesh
 *        (rocks, trees) over a terrain, and the placements they give.
 *
 * **The grid.** A rule lays a square grid of cells @ref scatter_rule::spacing
 * metres across over the terrain, from its -X, +Y corner (the corner its
 * maps start at, assets/terrain.hpp), and gives each cell one candidate: a
 * point moved from the cell's centre by up to @ref scatter_rule::jitter of
 * half a cell along each axis. A candidate is kept with a chance of
 * @ref scatter_rule::density times the weight of the terrain's layers there
 * (@ref scatter_rule::layer_weights) times the rule's mask, and only where
 * the surface lies within the rule's height and slope limits and is no
 * hole. Two placements are at least @c spacing × (1 - @c jitter) apart.
 *
 * **Determinism.** Every random choice of a cell (its offset, whether it is
 * kept, its yaw and scale) comes from a hash of the rule's seed and the
 * cell's column and row, never from the cells around it, so the same rule
 * over the same maps gives the same placements, and the cells a terrain
 * edit reaches (@ref scatter_cells_over) can be placed again on their own
 * (@ref scatter_cells), leaving every other placement where it was.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    /** @brief Where and how a rule scatters its copies (see the file comment). */
    struct scatter_rule
    {
        /** @brief The side of a grid cell, in metres: one candidate per cell. */
        float spacing{4.0f};

        /** @brief How far, in [0, 1], a candidate moves from its cell's centre, as a share of half a cell. */
        float jitter{1.0f};

        /** @brief The chance, in [0, 1], a candidate is kept where every other weight is 1. */
        float density{1.0f};

        /**
         * @brief How much each of the terrain's four layers allows a copy,
         *        a layer per component, in [0, 1]: the candidate's weight is
         *        these averaged by the splat map's weights there (each layer
         *        alike without a splat map).
         */
        core::math::vec4 layer_weights{1.0f, 1.0f, 1.0f, 1.0f};

        /** @brief The lowest and highest surface a copy stands on, in metres above the terrain's bottom. */
        float min_height{-1.0e9f};
        float max_height{1.0e9f};

        /** @brief The least and the most steep surface a copy stands on, in degrees from level. */
        float min_slope{0.0f};
        float max_slope{90.0f};

        /** @brief The smallest and largest uniform scale of a copy, picked evenly between them. */
        float min_scale{1.0f};
        float max_scale{1.0f};

        /** @brief Whether each copy is turned by a random angle about its up axis. */
        bool random_yaw{true};

        /** @brief How far, in [0, 1], a copy's up axis leans from the terrain's +Z to the surface's normal. */
        float align_to_normal{0.0f};

        /** @brief How far a copy is lowered along the terrain's -Z, in metres (negative raises it). */
        float sink{0.0f};

        /** @brief The seed of every random choice; rules alike but for it scatter differently. */
        uint32_t seed{0};

        friend bool operator==(const scatter_rule&, const scatter_rule&) = default;
    };

    /**
     * @brief What a rule scatters over: a placed heightmap, its splat map
     *        (whose all-zero texels are holes) and a mask, each optional but
     *        the heightfield, which outlive the view.
     */
    struct scatter_surface
    {
        terrain_heightfield field{};

        /** @brief The splat map, each channel a layer's weight; null or empty for none. */
        const image* splat{nullptr};

        /**
         * @brief A mask over the terrain as its maps lie, its red channel
         *        scaling the chance a candidate is kept (0 none, 255 all);
         *        null or empty for none.
         */
        const image* mask{nullptr};
    };

    /** @brief One copy a rule placed, in the terrain's space. */
    struct scatter_placement
    {
        /** @brief Where the copy stands: on the surface, lowered by the rule's sink. */
        core::math::vec3 position{};

        /** @brief The surface's unit normal there. */
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};

        /** @brief The copy's turn about its up axis, in radians. */
        float yaw{0.0f};

        /** @brief The copy's uniform scale. */
        float scale{1.0f};

        friend bool operator==(const scatter_placement&, const scatter_placement&) = default;
    };

    /** @brief A rectangle of grid cells: columns [min_x, max_x), rows [min_y, max_y). */
    struct scatter_cells_rect
    {
        uint32_t min_x{0};
        uint32_t min_y{0};
        uint32_t max_x{0};
        uint32_t max_y{0};

        /** @brief Whether the rectangle holds no cell. */
        constexpr bool empty() const noexcept
        {
            return max_x <= min_x || max_y <= min_y;
        }

        friend constexpr bool operator==(const scatter_cells_rect&, const scatter_cells_rect&) = default;
    };

    /** @brief The cells along each side of the grid @p rule lays over @p field; 0 for an invalid one. */
    ALPHA_API uint32_t scatter_grid_size(const scatter_rule& rule, const terrain_heightfield& field) noexcept;

    /**
     * @brief The cells whose placement a change to the surface between the
     *        terrain points (@p min_x, @p min_y) and (@p max_x, @p max_y)
     *        can move: those within two sample spacings of it, as a
     *        point's height reads the samples around it and its slope the
     *        heights a sample spacing to either side.
     */
    ALPHA_API scatter_cells_rect scatter_cells_over(
        const scatter_rule& rule, const terrain_heightfield& field, float min_x, float min_y, float max_x, float max_y);

    /**
     * @brief The cells whose placement a change to the heightmap samples
     *        @p samples (columns and rows, as @c terrain_rect counts them)
     *        can move, @ref scatter_cells_over the area they cover.
     */
    ALPHA_API scatter_cells_rect scatter_cells_of_samples(const scatter_rule& rule,
                                                          const terrain_heightfield& field,
                                                          uint32_t min_column,
                                                          uint32_t min_row,
                                                          uint32_t max_column,
                                                          uint32_t max_row);

    /**
     * @brief Appends to @p out the copies @p rule places in the cells
     *        @p cells of the grid over @p surface, row by row; nothing for
     *        an invalid heightfield or a rule of no spacing.
     */
    ALPHA_API void scatter_cells(const scatter_surface& surface,
                                 const scatter_rule& rule,
                                 const scatter_cells_rect& cells,
                                 std::vector<scatter_placement>& out);

    /** @brief The copies @p rule places over the whole of @p surface (@ref scatter_cells over every cell). */
    ALPHA_API std::vector<scatter_placement> scatter(const scatter_surface& surface, const scatter_rule& rule);

    /** @brief The cells along each side of a chunk, the part of the grid a scatter component places again at the least.
     */
    inline constexpr uint32_t scatter_chunk_cells = 16;

    /**
     * @brief The copies @p rule places over the whole of @p surface, chunk
     * by chunk (@ref scatter_chunk_cells cells a side, the chunks row by
     * row, each one's cells row by row): the order a scatter component
     * draws them in, so its first @c max_instances are the ones it draws.
     */
    ALPHA_API std::vector<scatter_placement> scatter_by_chunks(const scatter_surface& surface,
                                                               const scatter_rule& rule);

    /**
     * @brief The matrix that places a copy at @p placement, in the
     *        terrain's space: scaled, turned by its yaw about its up axis,
     *        that axis leant from +Z towards the normal by
     *        @p align_to_normal, and moved to its position.
     */
    ALPHA_API core::math::mat4 scatter_transform(const scatter_placement& placement, float align_to_normal) noexcept;

    /**
     * @brief The bytes of a baked set of placements: a little-endian file
     *        of the magic @c ASCT, a version, the count and each
     *        placement's position, normal, yaw and scale as floats.
     */
    ALPHA_API std::vector<std::byte> encode_scatter_placements(std::span<const scatter_placement> placements);

    /**
     * @brief Reads the placements @ref encode_scatter_placements wrote; nothing,
     *        with @p error saying why, for bytes that are not such a file.
     */
    ALPHA_API std::optional<std::vector<scatter_placement>> decode_scatter_placements(std::span<const std::byte> bytes,
                                                                                      std::string& error);
} // namespace assets
