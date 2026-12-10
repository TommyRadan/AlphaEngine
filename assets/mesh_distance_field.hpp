// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_distance_field.hpp
 * @brief A mesh's signed distance field: how far each point of a grid
 *        around its full level lies from its surface, negative inside, kept
 *        as sparse bricks.
 *
 * **The grid.** Samples lie on a lattice of cubic voxels of
 * @ref mesh_distance_field::voxel_size in the mesh's object space, from
 * @ref mesh_distance_field::origin, over the mesh's bounds grown by a margin
 * of @ref distance_field_options::band_voxels voxels on every side. The
 * voxel size is the inverse of @ref distance_field_options::voxels_per_unit,
 * grown where the bounds would otherwise need more than
 * @ref distance_field_options::max_samples samples along an axis.
 *
 * **The bricks.** The lattice is cut into bricks of
 * @ref distance_field_brick_samples samples along each axis, spanning
 * @ref distance_field_brick_cells voxels, so a brick shares its last
 * samples with the next one and a sampler filters within a brick alone,
 * without seams. A brick the surface passes within the band of
 * (@ref mesh_distance_field::band) keeps its samples, quantised to 8 bits
 * over [-band, band] (@ref quantize_distance); every other brick is one
 * value, the band's distance with its sign, since every distance in it lies
 * past the band.
 *
 * **The distances.** Each sample's distance is that to the nearest triangle
 * of the mesh's full level (@ref full_level_index_count), found through
 * the triangles' @ref bvh (@ref nearest_bvh), clamped to the band. Its sign
 * is the ray parity of the point: inside when at least two of three fixed
 * rays cross the surface an odd number of times
 * (@ref count_bvh_crossings), so an open or cracked mesh, whose rays
 * disagree near the opening, still takes the sign most of them see.
 *
 * The triangles are put in one order, independent of the order of the
 * mesh's indices, before the hierarchy is built, so the same surface gives
 * the same field whatever an optimiser did to its indices: the cook's
 * optimised model and a loose import of the same glTF get the same bytes.
 * The build is single-threaded and deterministic.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    struct bvh_triangle;
    struct mesh_data;

    /** @brief The samples along each axis of a brick. */
    inline constexpr uint32_t distance_field_brick_samples = 8;

    /** @brief The voxels a brick spans along each axis: its samples less the one it shares with the next. */
    inline constexpr uint32_t distance_field_brick_cells = distance_field_brick_samples - 1;

    /** @brief The samples of a brick. */
    inline constexpr uint32_t distance_field_brick_size =
        distance_field_brick_samples * distance_field_brick_samples * distance_field_brick_samples;

    /**
     * @brief The flag of a brick table entry that holds one value for the
     *        whole brick, the quantised distance in its low byte.
     */
    inline constexpr uint32_t distance_field_uniform_brick = 0x80000000u;

    /** @brief How @ref build_mesh_distance_field lays the grid out. */
    struct distance_field_options
    {
        /** @brief Voxels per unit of the mesh's object space, before @ref max_samples caps them. */
        float voxels_per_unit{8.0f};
        /** @brief The most samples along an axis. */
        uint32_t max_samples{64};
        /** @brief The band the distances are kept within, and the margin around the bounds, in voxels. */
        uint32_t band_voxels{4};
    };

    /** @brief A mesh's signed distance field; see the file comment. */
    struct mesh_distance_field
    {
        /** @brief The object-space position of the first sample. */
        core::math::vec3 origin{};
        /** @brief The edge of a voxel, the distance between neighbouring samples. */
        float voxel_size{0.0f};
        /** @brief The bricks along each axis. */
        std::array<uint32_t, 3> bricks{};
        /** @brief The distances are clamped to [-band, band]. */
        float band{0.0f};
        /**
         * @brief One entry per brick, x fastest, then y, then z: the index of
         *        its samples in @ref samples (in bricks), or
         *        @ref distance_field_uniform_brick with its quantised value.
         */
        std::vector<uint32_t> brick_table;
        /**
         * @brief The kept bricks' samples, @ref distance_field_brick_size
         *        each, x fastest, quantised by @ref quantize_distance.
         */
        std::vector<uint8_t> samples;

        bool operator==(const mesh_distance_field&) const = default;

        /** @brief Whether the field has no bricks. */
        bool empty() const noexcept
        {
            return brick_table.empty();
        }

        /** @brief The samples along each axis: each brick's cells, plus the last sample. */
        std::array<uint32_t, 3> sample_counts() const noexcept
        {
            return {bricks[0] * distance_field_brick_cells + 1,
                    bricks[1] * distance_field_brick_cells + 1,
                    bricks[2] * distance_field_brick_cells + 1};
        }

        /** @brief The bricks whose samples are kept. */
        uint32_t kept_bricks() const noexcept
        {
            return static_cast<uint32_t>(samples.size() / distance_field_brick_size);
        }

        /** @brief The object-space box the samples span. */
        ALPHA_API core::math::aabb grid_bounds() const noexcept;

        /** @brief The distance at sample (@p x, @p y, @p z), which must lie on the grid. */
        ALPHA_API float sample(uint32_t x, uint32_t y, uint32_t z) const noexcept;

        /**
         * @brief The distance at the object-space point @p point, filtered
         *        trilinearly between the samples around it; a point off the
         *        grid takes the distance at the nearest point on it plus the
         *        way there.
         */
        ALPHA_API float distance_at(const core::math::vec3& point) const noexcept;
    };

    /** @brief @p distance clamped to [-@p band, @p band] and quantised to 8 bits over it. */
    ALPHA_API uint8_t quantize_distance(float distance, float band) noexcept;

    /** @brief The distance @p value stands for in a field of band @p band. */
    ALPHA_API float dequantize_distance(uint8_t value, float band) noexcept;

    /**
     * @brief The indices of @p mesh's full level: the first index count of
     *        its first level of detail, else the end of its last full-level
     *        cluster, else every index (a cluster hierarchy's coarser
     *        clusters and the coarser levels of detail follow it).
     */
    ALPHA_API std::size_t full_level_index_count(const mesh_data& mesh) noexcept;

    /**
     * @brief The triangles of @p mesh's full level (@ref full_level_index_count),
     *        in object space, in the order of its indices (of its vertices
     *        when it has none); a triangle naming a vertex it lacks is left
     *        out. Empty when its records hold no position.
     */
    ALPHA_API std::vector<bvh_triangle> full_level_triangles(const mesh_data& mesh);

    /**
     * @brief The field of the surface @p triangles make, over @p bounds;
     *        @c std::nullopt for no triangle or empty bounds.
     */
    ALPHA_API std::optional<mesh_distance_field> build_distance_field(std::span<const bvh_triangle> triangles,
                                                                      const core::math::aabb& bounds,
                                                                      const distance_field_options& options = {});

    /**
     * @brief The field of @p mesh's full level, its positions read as a
     *        @c vec3 at the start of every vertex record; @c std::nullopt
     *        for geometry with no triangle.
     */
    ALPHA_API std::optional<mesh_distance_field> build_mesh_distance_field(const mesh_data& mesh,
                                                                           const distance_field_options& options = {});
} // namespace assets
