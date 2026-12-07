// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file frame_regions.hpp
 * @brief Which copies of a multi-buffered buffer a host write may land
 *        in without waiting for the GPU.
 *
 * A @c dynamic_data buffer on a backend with several frames in flight
 * holds one copy ("region") per frame slot: the frame recorded into a
 * slot reads that slot's copy, and the host writes the current slot's
 * copy while the frames in flight read theirs. A copy is safe to write
 * once no frame still executing reads it, which a backend tells from its
 * submission stamps: a fence or timeline value that every submission
 * advances and the GPU reaches in order. The frame that last recorded
 * into a slot read the slot's copy only if it was submitted after the
 * buffer was made, and reads it no longer once the GPU has reached the
 * stamp of its last submission.
 *
 * So a write to a buffer made since the frames in flight were submitted,
 * as a material's first parameters are written in the update that
 * creates it, lands in every copy at once and waits for nothing, however
 * far the GPU is behind; a write to an older buffer lands in the current
 * slot's copy, after the backend has waited for the frame that last read
 * it if that frame is still executing, and in every other copy no frame
 * in flight reads, and the copies left out catch up as their slots come
 * round.
 *
 * Plain arithmetic over the stamps, with no device; it is unit-tested.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace rendering_engine::gpu
{
    /**
     * @brief Whether a frame still executing may read the copy a frame slot
     *        holds of a multi-buffered buffer.
     * @param slot_stamp The stamp of the last submission of the frame that
     *        last recorded into the slot; 0 when no frame has.
     * @param created_stamp The stamp the next submission was to carry when
     *        the buffer was made.
     * @param completed_stamp The last stamp the GPU has reached.
     */
    constexpr bool region_in_flight(uint64_t slot_stamp, uint64_t created_stamp, uint64_t completed_stamp) noexcept
    {
        return slot_stamp >= created_stamp && slot_stamp > completed_stamp;
    }

    /**
     * @brief The copies a host write lands in, as a mask with bit @c r set for
     *        copy @c r: the current slot's, which the caller has made safe to
     *        write (by waiting for the frame that last read it when
     *        @ref region_in_flight says that frame is still executing), and
     *        every other copy no frame in flight reads.
     * @param slot_stamps Per slot, the stamp of the last submission of the
     *        frame that last recorded into it (see @ref region_in_flight);
     *        one per copy, at most 32.
     * @param current The slot the host writes for.
     * @param created_stamp The stamp the next submission was to carry when
     *        the buffer was made.
     * @param completed_stamp The last stamp the GPU has reached.
     */
    constexpr uint32_t regions_to_write(std::span<const uint64_t> slot_stamps,
                                        uint32_t current,
                                        uint64_t created_stamp,
                                        uint64_t completed_stamp) noexcept
    {
        uint32_t mask = 0;
        for (size_t region = 0; region < slot_stamps.size() && region < 32; ++region)
        {
            if (region == current || !region_in_flight(slot_stamps[region], created_stamp, completed_stamp))
            {
                mask |= uint32_t{1} << region;
            }
        }
        return mask;
    }
} // namespace rendering_engine::gpu
