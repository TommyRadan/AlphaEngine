// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file packed_volumes.hpp
 * @brief The GPU layout of the volumes the volumetric fog pass marches:
 *        the grids of every drawn volume packed into one buffer of 32-bit
 *        words, and each view's records of the volumes it marches.
 *
 * **The grid buffer** (@ref plan_volume_grids, @ref write_volume_grids)
 * holds each distinct grid once, its buffer copied as NanoVDB wrote it at a
 * byte offset that is a multiple of 32, so a grid's own offsets, which
 * PNanoVDB adds to the grid's address, keep the alignment NanoVDB gives
 * them; the shader reads a grid by its offset (@ref gpu_volume::density_grid)
 * from a @c StructuredBuffer<uint>, with 32-bit loads alone. A grid that
 * would carry the buffer past its limit is left out, and so is every volume
 * whose density grid it is.
 *
 * **A view's records** (@ref pack_view_volumes) are the drawn volumes whose
 * box meets the view's frustum and whose density grid the buffer holds,
 * nearest the view's eye first, up to @ref max_view_volumes: what bounds a
 * pixel's cost however many volumes the world holds.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/frustum.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/volumes/volume.hpp>

namespace assets
{
    struct volume_grid;
} // namespace assets

namespace rendering_engine
{
    /** @brief The most volumes a view marches (@c VOLUME_MAX_RECORDS in the fog shader). */
    inline constexpr std::uint32_t max_view_volumes = 8;

    /** @brief The offset that names no grid: a volume without a temperature grid. */
    inline constexpr std::uint32_t no_volume_grid = 0xffffffffu;

    /** @brief The offset that names the view's simulated fluid's texture in place of a grid of the buffer. */
    inline constexpr std::uint32_t fluid_volume_grid = 0xfffffffeu;

    /**
     * @brief One volume a view marches, std430, mirroring @c VolumeRecord
     *        in @c shaders/passes/volumetric_fog.hlsl.
     */
    struct gpu_volume
    {
        /** @brief Maps a point of render space into the grids' world space. */
        core::math::mat4 to_grid{1.0f};
        /** @brief xyz the near corner of the density grid's active voxels in its world space; w the density scale. */
        core::math::vec4 bounds_min{0.0f};
        /** @brief xyz the far corner; w the shortest step through the volume, its smallest voxel in render units. */
        core::math::vec4 bounds_max{0.0f};
        /** @brief rgb the albedo; w the emission strength at 1500 K. */
        core::math::vec4 albedo{1.0f};
        /** @brief x the kelvin per temperature value, y the kelvin at 0; zw unused. */
        core::math::vec4 temperature{0.0f};
        /** @brief The byte offset of the density grid in the grid buffer. */
        std::uint32_t density_grid{0};
        /** @brief The byte offset of the temperature grid, or @ref no_volume_grid. */
        std::uint32_t temperature_grid{no_volume_grid};
        std::uint32_t pad0{0};
        std::uint32_t pad1{0};
    };
    static_assert(sizeof(gpu_volume) == 144, "gpu_volume mirrors the shader's VolumeRecord");

    /** @brief Where each distinct grid of a set of volumes lies in the grid buffer. */
    struct volume_grid_pack
    {
        /** @brief The grids the buffer holds, in the order they lie in it. */
        std::vector<const assets::volume_grid*> grids;
        /** @brief Each grid's byte offset, a multiple of 32. */
        std::vector<std::uint32_t> offsets;
        /** @brief The buffer's size in 32-bit words. */
        std::size_t words{0};
        /** @brief The distinct grids left out for the buffer's limit. */
        std::size_t dropped{0};

        /** @brief The byte offset of @p grid, or @ref no_volume_grid when the buffer does not hold it. */
        [[nodiscard]] ALPHA_API std::uint32_t offset_of(const assets::volume_grid* grid) const noexcept;
    };

    /**
     * @brief Plans the grid buffer of @p volumes: the density and temperature
     *        grid of each drawn one, each distinct grid once in the order met,
     *        within @p max_bytes.
     */
    ALPHA_API volume_grid_pack plan_volume_grids(std::span<const volume_proxy* const> volumes, std::size_t max_bytes);

    /** @brief Writes the grids @p pack plans into @p out, its @ref volume_grid_pack::words words, zero between them. */
    ALPHA_API void write_volume_grids(const volume_grid_pack& pack, std::span<std::uint32_t> out);

    /**
     * @brief Replaces @p out with the records of the drawn @p volumes a view
     *        marches: those whose box meets @p view and whose density grid
     *        @p pack holds, nearest @p eye first, at most
     *        @ref max_view_volumes.
     */
    ALPHA_API void pack_view_volumes(std::span<const volume_proxy* const> volumes,
                                     const volume_grid_pack& pack,
                                     const core::math::frustum& view,
                                     const core::math::vec3& eye,
                                     std::vector<gpu_volume>& out);

    struct fluid_frame_entry;

    /**
     * @brief Adds to @p records the record of the nearest of @p fluids
     *        whose box meets @p view, sampled from its texture
     *        (@ref fluid_volume_grid) where the shader samples a grid, in
     *        place of the farthest record when @p records is full.
     * @return The index in @p fluids of the fluid added, or -1 for none.
     */
    ALPHA_API int append_view_fluid(std::span<const fluid_frame_entry> fluids,
                                    const core::math::frustum& view,
                                    const core::math::vec3& eye,
                                    std::vector<gpu_volume>& records);
} // namespace rendering_engine
