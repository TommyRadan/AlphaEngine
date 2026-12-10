// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/d3d12/d3d12_copy_footprint.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    copy_rows region_copy_rows(texture_format format, const texture_copy_region& region) noexcept
    {
        const uint32_t block = texture_block_extent(format);
        copy_rows out{};
        out.row_bytes = (region.width + block - 1) / block * texel_size_bytes(format);
        out.rows = (region.height + block - 1) / block;
        out.slices = region.depth;
        return out;
    }

    uint64_t footprint_row_pitch(uint32_t row_bytes) noexcept
    {
        return (uint64_t{row_bytes} + footprint_pitch_alignment - 1) / footprint_pitch_alignment *
               footprint_pitch_alignment;
    }

    bool footprint_is_packed(const copy_rows& rows, uint64_t offset) noexcept
    {
        return rows.row_bytes % footprint_pitch_alignment == 0 && offset % footprint_placement_alignment == 0;
    }

    uint64_t footprint_size(const copy_rows& rows) noexcept
    {
        return footprint_row_pitch(rows.row_bytes) * rows.rows * rows.slices;
    }

    uint32_t repack_copy_count(const copy_rows& rows) noexcept
    {
        if (rows.row_bytes == 0 || rows.rows == 0 || rows.slices == 0)
        {
            return 0;
        }
        return footprint_row_pitch(rows.row_bytes) == rows.row_bytes ? 1u : rows.rows * rows.slices;
    }

    repack_span repack_copy(const copy_rows& rows, uint32_t index) noexcept
    {
        const uint64_t pitch = footprint_row_pitch(rows.row_bytes);
        if (pitch == rows.row_bytes)
        {
            return repack_span{0, 0, pitch * rows.rows * rows.slices};
        }
        return repack_span{pitch * index, uint64_t{rows.row_bytes} * index, rows.row_bytes};
    }
} // namespace rendering_engine::gpu::backend::d3d12
