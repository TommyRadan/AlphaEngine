// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file upload_ring.hpp
 * @brief The arithmetic of the per-frame upload allocator: a linear ring
 *        over one buffer, retired a frame at a time.
 *
 * @ref device::allocate_upload hands out short-lived slices of one
 * host-visible buffer for the constants a frame writes once and the GPU
 * reads during that frame (the per-view block, the lights, a post pass's
 * parameters). Each slice is written once from the host, sequentially,
 * and bound through a dynamic uniform-buffer slot with the slice's offset,
 * so nothing is replicated per frame slot and nothing is ever read back
 * from the mapping.
 *
 * The ring tracks positions as ever-growing byte counts; the offset in
 * the buffer is the position modulo the capacity. Allocations advance
 * the head. A slice that would straddle the end of the buffer starts at
 * the beginning of the next lap instead, so every slice is contiguous.
 * @ref end_frame records the head as the extent of the frame recorded in
 * a frame slot, and @ref begin_frame, called once the device has waited
 * for the frame that last used the slot, moves the tail past it: frames
 * use their slots round-robin, so the frame being retired is always the
 * oldest one in flight. An allocation that would overtake the tail fails
 * rather than overwrite what a frame in flight still reads.
 *
 * It owns no memory and runs without a device; it is unit-tested.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace rendering_engine::gpu
{
    class upload_ring
    {
    public:
        upload_ring() = default;

        /**
         * @brief A ring of @p capacity bytes shared by @p frame_slots
         *        frame slots, empty.
         *
         * @p capacity should be a multiple of every alignment @ref
         * allocate is asked for, so an aligned position is aligned in
         * the buffer too.
         */
        upload_ring(size_t capacity, uint32_t frame_slots);

        /**
         * @brief Starts the frame recorded in @p slot: the frame that
         *        last recorded there has retired, so its slices are free.
         */
        void begin_frame(uint32_t slot);

        /// @brief Ends the frame recorded in @p slot, which owns every slice up to the head.
        void end_frame(uint32_t slot);

        /**
         * @brief Reserves @p size bytes aligned to @p alignment (a power
         *        of two).
         * @return The slice's byte offset in the buffer, or nothing when
         *         the ring cannot hold it without overwriting a slice a
         *         frame in flight still reads (or @p size is 0 or larger
         *         than the ring).
         */
        std::optional<size_t> allocate(size_t size, size_t alignment);

        /// @brief The buffer size the ring partitions.
        size_t capacity() const noexcept
        {
            return m_capacity;
        }

        /// @brief Bytes between the tail and the head: what frames in flight and the current frame hold.
        size_t used() const noexcept
        {
            return static_cast<size_t>(m_head - m_tail);
        }

        /// @brief The largest @ref used has been since construction.
        size_t high_water() const noexcept
        {
            return m_high_water;
        }

    private:
        size_t m_capacity{0};
        // Positions in bytes since construction; the buffer offset of a
        // position is position % m_capacity.
        uint64_t m_head{0};
        uint64_t m_tail{0};
        // The head at the end of the frame each slot last recorded, the
        // position the tail moves to when that frame retires.
        std::vector<uint64_t> m_slot_ends;
        size_t m_high_water{0};
    };
} // namespace rendering_engine::gpu
