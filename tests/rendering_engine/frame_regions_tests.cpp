// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/frame_regions.hpp>

namespace gpu = rendering_engine::gpu;

TEST_CASE("frame regions: a copy is in flight only while a frame that read the buffer is executing")
{
    // The slot's frame signalled 10; the GPU has reached 7.
    CHECK(gpu::region_in_flight(10, 5, 7));
    CHECK(gpu::region_in_flight(10, 10, 7));
    // Made after that frame was submitted: the frame never read it.
    CHECK_FALSE(gpu::region_in_flight(10, 11, 7));
    // That frame has completed.
    CHECK_FALSE(gpu::region_in_flight(10, 5, 10));
    CHECK_FALSE(gpu::region_in_flight(10, 5, 12));
    // No frame has recorded into the slot.
    CHECK_FALSE(gpu::region_in_flight(0, 1, 0));
}

TEST_CASE("frame regions: a buffer made since the frames in flight were submitted is written in every copy")
{
    // Two frames in flight, neither complete: slot 0's signalled 8, slot 1's 9. A material made between frames
    // takes the stamp the next submission carries.
    const std::array<uint64_t, 2> stamps{8, 9};
    CHECK(gpu::regions_to_write(stamps, 0, 10, 6) == 0b11u);
    CHECK(gpu::regions_to_write(stamps, 1, 10, 6) == 0b11u);
}

TEST_CASE("frame regions: an older buffer is written in the current copy and the copies no frame in flight reads")
{
    const std::array<uint64_t, 2> stamps{8, 9};
    // Both frames still executing: only the current slot's copy, which the caller waited for.
    CHECK(gpu::regions_to_write(stamps, 0, 3, 6) == 0b01u);
    CHECK(gpu::regions_to_write(stamps, 1, 3, 6) == 0b10u);
    // Slot 0's frame has completed: its copy is written too, whichever slot is current.
    CHECK(gpu::regions_to_write(stamps, 1, 3, 8) == 0b11u);
    // Made between the two frames' submissions: slot 0's frame never read it.
    CHECK(gpu::regions_to_write(stamps, 1, 9, 6) == 0b11u);
    CHECK(gpu::regions_to_write(stamps, 0, 9, 6) == 0b01u);
}

TEST_CASE("frame regions: three frames in flight")
{
    const std::array<uint64_t, 3> stamps{12, 4, 9};
    // Slot 1's frame completed long ago; slot 2's frame is the only other one still executing that read the buffer.
    CHECK(gpu::regions_to_write(stamps, 0, 5, 6) == 0b011u);
    // Made after slot 2's frame was submitted.
    CHECK(gpu::regions_to_write(stamps, 0, 10, 6) == 0b111u);
}
