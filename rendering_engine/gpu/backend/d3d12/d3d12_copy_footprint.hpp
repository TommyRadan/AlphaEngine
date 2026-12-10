// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_copy_footprint.hpp
 * @brief How the Direct3D 12 backend copies a texture region into the
 *        tightly packed rows the RHI's copies write.
 *
 * @c CopyTextureRegion writes a buffer through a placed footprint, whose
 * rows start a multiple of @ref footprint_pitch_alignment bytes apart and
 * whose first row starts at a multiple of
 * @ref footprint_placement_alignment, while
 * @c command_encoder::copy_texture_to_buffer writes rows of the region's
 * width, one after another, at any offset. A copy whose rows and offset
 * already meet both alignments writes the destination directly; any other
 * writes a scratch buffer laid out as the footprint and then moves the
 * rows into place with @ref repack_copy_count buffer copies
 * (@ref repack_copy). The rules run without a device and are unit-tested
 * on every platform.
 */

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/texture.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief The byte multiple a placed footprint's rows start at, as @c D3D12_TEXTURE_DATA_PITCH_ALIGNMENT. */
    constexpr uint32_t footprint_pitch_alignment = 256;

    /** @brief The byte multiple a placed footprint starts at, as @c D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT. */
    constexpr uint32_t footprint_placement_alignment = 512;

    /** @brief The rows a copy between a texture region and tightly packed texels moves. */
    struct copy_rows
    {
        /** @brief The bytes of one packed row: the region's width in texels, in blocks for a compressed format. */
        uint32_t row_bytes{0};
        /** @brief The rows of one slice: the region's height, in blocks for a compressed format. */
        uint32_t rows{0};
        /** @brief The slices: the region's depth. */
        uint32_t slices{0};
    };

    /** @brief One buffer-to-buffer copy that moves footprint rows to their packed place. */
    struct repack_span
    {
        /** @brief Where the bytes start in the footprint, from its first row. */
        uint64_t footprint_offset{0};
        /** @brief Where they go in the packed rows, from their first row. */
        uint64_t packed_offset{0};
        uint64_t size{0};
    };

    /** @brief The rows of @p region of a texture of @p format. */
    copy_rows region_copy_rows(texture_format format, const texture_copy_region& region) noexcept;

    /** @brief The distance between two rows of @p row_bytes in a placed footprint. */
    uint64_t footprint_row_pitch(uint32_t row_bytes) noexcept;

    /**
     * @brief Whether @p rows packed at @p offset in a buffer are already a
     *        placed footprint: their rows a whole pitch long and the first
     *        one at a placement boundary.
     */
    bool footprint_is_packed(const copy_rows& rows, uint64_t offset) noexcept;

    /** @brief The bytes a placed footprint of @p rows spans, every row a whole pitch long. */
    uint64_t footprint_size(const copy_rows& rows) noexcept;

    /**
     * @brief The buffer copies that move a footprint of @p rows into packed
     *        rows: one for every row, or one in all when the rows are
     *        already a whole pitch long.
     */
    uint32_t repack_copy_count(const copy_rows& rows) noexcept;

    /** @brief Copy @p index (below @ref repack_copy_count) of the repacking of a footprint of @p rows. */
    repack_span repack_copy(const copy_rows& rows, uint32_t index) noexcept;
} // namespace rendering_engine::gpu::backend::d3d12
