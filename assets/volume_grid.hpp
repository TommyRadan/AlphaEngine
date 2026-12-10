// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file volume_grid.hpp
 * @brief Sparse volumes: the NanoVDB grids of a @c .nvdb file, read into
 *        the buffers the renderer's volumes and the CPU sample alike.
 *
 * **The file** (@ref read_volume) is a NanoVDB file as NanoVDB's own tools
 * write it (@c nanovdb_convert turns an OpenVDB @c .vdb file into one): one
 * or more segments, each a 16-byte header (the magic @c NanoVDB0 or
 * @c NanoVDB2, the version, the number of grids and the codec), then for
 * each grid its 176 bytes of metadata followed by its name, then each
 * grid's buffer. Only uncompressed files (codec 0) of NanoVDB's major
 * version 32 are read, and only grids of 32-bit floats; a file of another
 * codec, version or grid type is refused with the reason, so the cook fails
 * on it rather than ship what the engine cannot draw. A grid's buffer must
 * hold at most 4 GiB, since the shaders address it in 32 bits.
 *
 * **A grid** (@ref volume_grid) keeps its buffer as it was written, as
 * 32-bit words, which PNanoVDB (@c vendor/pnanovdb/PNanoVDB.h) reads on the
 * CPU here and in HLSL on the GPU from a storage buffer, the same code on
 * both. A volume's grids are found by name (@ref volume_asset::find): the
 * renderer reads @c density and, when there is one, @c temperature.
 *
 * **Sampling.** @ref volume_value reads the value stored at a voxel of the
 * grid's index space (the background value, 0 for a fog volume, outside
 * its active voxels), and @ref sample_volume_index and @ref
 * sample_volume_world interpolate trilinearly between the eight voxels
 * around a point of index space or of the grid's world space, where voxel
 * @c (i, j, k) holds the value at its centre, the point @c (i, j, k) of
 * index space. They are the CPU twins of the shader's sampling.
 */

#pragma once

#include <core/export.hpp>
#include <core/math/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace assets
{
    /** @brief One grid of a NanoVDB file: its name, its buffer and where it lies. */
    struct volume_grid
    {
        /** @brief The grid's name (@c density, @c temperature, ...). */
        std::string name;
        /** @brief The grid's buffer as NanoVDB wrote it, in 32-bit words. */
        std::vector<std::uint32_t> words;
        /** @brief The first voxel of the grid's active voxels' bounds, in index space. */
        std::array<std::int32_t, 3> index_min{};
        /** @brief The last voxel of those bounds, included. */
        std::array<std::int32_t, 3> index_max{};
        /** @brief The bounds of the active voxels in the grid's world space. */
        core::math::vec3 world_min{0.0f};
        /** @brief The far corner of those bounds. */
        core::math::vec3 world_max{0.0f};
        /** @brief The size of a voxel in world units, per axis. */
        core::math::vec3 voxel_size{1.0f};
        /** @brief The number of active voxels. */
        std::uint64_t active_voxels{0};
    };

    /** @brief The grids of a NanoVDB file, in the order the file holds them. */
    struct volume_asset
    {
        std::vector<volume_grid> grids;

        /** @brief The first grid of that name, or null. */
        [[nodiscard]] const volume_grid* find(std::string_view name) const noexcept;
    };

    /**
     * @brief Reads the grids of a NanoVDB file.
     * @param bytes The file's bytes.
     * @param label What the file is called in an error (its path).
     * @param error Set to the reason when the file is refused.
     * @return Its grids, or nothing when the file is not one the engine reads.
     */
    ALPHA_API std::optional<volume_asset>
    read_volume(std::span<const std::byte> bytes, std::string_view label, std::string& error);

    /** @brief The value stored at voxel @p ijk of @p grid's index space, its background outside its active voxels. */
    ALPHA_API float volume_value(const volume_grid& grid, const std::array<std::int32_t, 3>& ijk) noexcept;

    /** @brief The trilinear blend of the eight voxels around @p index, a point of @p grid's index space. */
    ALPHA_API float sample_volume_index(const volume_grid& grid, const core::math::vec3& index) noexcept;

    /** @brief @ref sample_volume_index at the point of index space @p world maps to by the grid's transform. */
    ALPHA_API float sample_volume_world(const volume_grid& grid, const core::math::vec3& world) noexcept;

    /** @brief The point of @p grid's index space that @p world, a point of its world space, maps to. */
    ALPHA_API core::math::vec3 volume_world_to_index(const volume_grid& grid, const core::math::vec3& world) noexcept;
} // namespace assets
