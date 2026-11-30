// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>

#include <rendering_engine/gpu/upload_ring.hpp>

namespace gpu = rendering_engine::gpu;

TEST_CASE("upload ring: allocations are aligned and follow each other")
{
    gpu::upload_ring ring{1024, 2};
    ring.begin_frame(0);
    CHECK(ring.allocate(100, 64) == std::optional<size_t>{0});
    CHECK(ring.allocate(10, 64) == std::optional<size_t>{128});
    CHECK(ring.allocate(64, 64) == std::optional<size_t>{192});
    CHECK(ring.used() == 256);
}

TEST_CASE("upload ring: zero-sized and oversized requests fail")
{
    gpu::upload_ring ring{256, 2};
    ring.begin_frame(0);
    CHECK_FALSE(ring.allocate(0, 16).has_value());
    CHECK_FALSE(ring.allocate(257, 16).has_value());
    CHECK(ring.allocate(256, 16) == std::optional<size_t>{0});
}

TEST_CASE("upload ring: a slice that would straddle the end starts the next lap")
{
    gpu::upload_ring ring{256, 2};
    ring.begin_frame(0);
    CHECK(ring.allocate(192, 64) == std::optional<size_t>{0});
    ring.end_frame(0);

    // Frame 0 retires when slot 0 comes round again; slot 1 holds nothing.
    ring.begin_frame(1);
    ring.end_frame(1);
    ring.begin_frame(0);
    CHECK(ring.used() == 0);

    // 64 bytes are left before the end: a 128-byte slice wraps to 0.
    CHECK(ring.allocate(128, 64) == std::optional<size_t>{0});
    CHECK(ring.used() == 192);
}

TEST_CASE("upload ring: a frame in flight keeps its slices until its slot comes round")
{
    gpu::upload_ring ring{512, 2};

    ring.begin_frame(0);
    CHECK(ring.allocate(256, 64) == std::optional<size_t>{0});
    ring.end_frame(0);

    // Frame 1 may use the other half, but not overwrite frame 0's.
    ring.begin_frame(1);
    CHECK(ring.allocate(256, 64) == std::optional<size_t>{256});
    CHECK_FALSE(ring.allocate(64, 64).has_value());
    ring.end_frame(1);

    // Frame 2 reuses slot 0: frame 0 has retired, frame 1 is in flight.
    ring.begin_frame(0);
    CHECK(ring.used() == 256);
    CHECK(ring.allocate(256, 64) == std::optional<size_t>{0});
    CHECK_FALSE(ring.allocate(64, 64).has_value());
    ring.end_frame(0);

    ring.begin_frame(1);
    CHECK(ring.used() == 256);
    CHECK(ring.allocate(64, 64) == std::optional<size_t>{256});
}

TEST_CASE("upload ring: steady per-frame use cycles through the buffer without failing")
{
    constexpr size_t capacity = 4096;
    gpu::upload_ring ring{capacity, 3};
    for (int frame = 0; frame < 1000; ++frame)
    {
        const auto slot = static_cast<uint32_t>(frame % 3);
        ring.begin_frame(slot);
        for (int block = 0; block < 5; ++block)
        {
            const std::optional<size_t> offset = ring.allocate(200, 256);
            REQUIRE(offset.has_value());
            CHECK(*offset % 256 == 0);
            CHECK(*offset + 200 <= capacity);
        }
        ring.end_frame(slot);
    }
    // Three frames of five 256-byte blocks, plus the wrap of a lap.
    CHECK(ring.high_water() <= capacity);
    CHECK(ring.high_water() >= 3 * 5 * 256 - 256);
}
