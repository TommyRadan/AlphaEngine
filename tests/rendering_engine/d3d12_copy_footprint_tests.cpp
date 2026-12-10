// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_copy_footprint.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;

    gpu::texture_copy_region region_of(uint32_t width, uint32_t height, uint32_t depth = 1)
    {
        gpu::texture_copy_region region{};
        region.width = width;
        region.height = height;
        region.depth = depth;
        return region;
    }

    // Runs the repacking on the bytes of a footprint, as the buffer copies
    // would on the GPU.
    std::vector<uint8_t> repack(const d3d12::copy_rows& rows, const std::vector<uint8_t>& footprint)
    {
        std::vector<uint8_t> packed(static_cast<size_t>(rows.row_bytes) * rows.rows * rows.slices, 0);
        for (uint32_t i = 0; i < d3d12::repack_copy_count(rows); ++i)
        {
            const d3d12::repack_span span = d3d12::repack_copy(rows, i);
            REQUIRE(span.footprint_offset + span.size <= footprint.size());
            REQUIRE(span.packed_offset + span.size <= packed.size());
            std::memcpy(packed.data() + span.packed_offset, footprint.data() + span.footprint_offset, span.size);
        }
        return packed;
    }
} // namespace

TEST_CASE("d3d12 copy footprint: a region's rows are its width in texels, or in blocks when compressed")
{
    const d3d12::copy_rows feedback = d3d12::region_copy_rows(gpu::texture_format::r32_uint, region_of(80, 45));
    CHECK(feedback.row_bytes == 320);
    CHECK(feedback.rows == 45);
    CHECK(feedback.slices == 1);

    const d3d12::copy_rows volume = d3d12::region_copy_rows(gpu::texture_format::rgba16_float, region_of(5, 3, 4));
    CHECK(volume.row_bytes == 40);
    CHECK(volume.rows == 3);
    CHECK(volume.slices == 4);

    // A 10x6 BC1 region is 3x2 blocks of 8 bytes.
    const d3d12::copy_rows blocks = d3d12::region_copy_rows(gpu::texture_format::bc1_rgba_unorm, region_of(10, 6));
    CHECK(blocks.row_bytes == 24);
    CHECK(blocks.rows == 2);
}

TEST_CASE("d3d12 copy footprint: rows start on 256-byte multiples")
{
    CHECK(d3d12::footprint_row_pitch(1) == 256);
    CHECK(d3d12::footprint_row_pitch(256) == 256);
    CHECK(d3d12::footprint_row_pitch(257) == 512);
    CHECK(d3d12::footprint_row_pitch(320) == 512);
    CHECK(d3d12::footprint_size({320, 45, 1}) == uint64_t{512} * 45);
    CHECK(d3d12::footprint_size({40, 3, 4}) == uint64_t{256} * 12);
}

TEST_CASE("d3d12 copy footprint: packed rows are a footprint only when aligned in pitch and in placement")
{
    CHECK(d3d12::footprint_is_packed({1024, 4, 1}, 0));
    CHECK(d3d12::footprint_is_packed({256, 4, 1}, 512));
    CHECK_FALSE(d3d12::footprint_is_packed({320, 45, 1}, 0));
    CHECK_FALSE(d3d12::footprint_is_packed({1024, 4, 1}, 256));
    CHECK_FALSE(d3d12::footprint_is_packed({1024, 4, 1}, 4));
}

TEST_CASE("d3d12 copy footprint: rows of a pitch of their own are repacked one at a time")
{
    const d3d12::copy_rows rows{320, 45, 1};
    REQUIRE(d3d12::repack_copy_count(rows) == 45);
    const d3d12::repack_span first = d3d12::repack_copy(rows, 0);
    CHECK(first.footprint_offset == 0);
    CHECK(first.packed_offset == 0);
    CHECK(first.size == 320);
    const d3d12::repack_span last = d3d12::repack_copy(rows, 44);
    CHECK(last.footprint_offset == uint64_t{512} * 44);
    CHECK(last.packed_offset == uint64_t{320} * 44);
    CHECK(last.size == 320);
    CHECK(last.footprint_offset + last.size <= d3d12::footprint_size(rows));
}

TEST_CASE("d3d12 copy footprint: rows a whole pitch long are moved in one copy")
{
    const d3d12::copy_rows rows{512, 8, 2};
    REQUIRE(d3d12::repack_copy_count(rows) == 1);
    const d3d12::repack_span all = d3d12::repack_copy(rows, 0);
    CHECK(all.footprint_offset == 0);
    CHECK(all.packed_offset == 0);
    CHECK(all.size == uint64_t{512} * 16);
    CHECK(d3d12::repack_copy_count({}) == 0);
}

TEST_CASE("d3d12 copy footprint: the repacked rows hold each row's texels in order, slice after slice")
{
    const d3d12::copy_rows rows{12, 3, 2};
    const uint64_t pitch = d3d12::footprint_row_pitch(rows.row_bytes);
    std::vector<uint8_t> footprint(d3d12::footprint_size(rows), 0xEE);
    for (uint32_t row = 0; row < rows.rows * rows.slices; ++row)
    {
        for (uint32_t byte = 0; byte < rows.row_bytes; ++byte)
        {
            footprint[row * pitch + byte] = static_cast<uint8_t>(row * rows.row_bytes + byte);
        }
    }
    const std::vector<uint8_t> packed = repack(rows, footprint);
    for (size_t i = 0; i < packed.size(); ++i)
    {
        CHECK(packed[i] == static_cast<uint8_t>(i));
    }
}
