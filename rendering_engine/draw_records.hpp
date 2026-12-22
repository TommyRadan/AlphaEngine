// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file draw_records.hpp
 * @brief The CPU mirror of the resident draw-data buffer: one record per
 *        mesh proxy slot, and which of them changed since they were last
 *        uploaded.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace rendering_engine
{
    /**
     * @brief One @ref gpu_draw_data per mesh proxy slot (the proxy handle's
     *        index), kept between frames, with the slots written since the
     *        last @ref take_dirty_ranges.
     *
     * The mesh draw builder writes a slot's record only when what it is
     * built from changed; a write of an equal record leaves the slot clean,
     * so only records that really changed are uploaded. The dirty slots are
     * handed out as half-open ranges in ascending order, a run of slots
     * merged with the next when no more than @c merge_gap clean slots lie
     * between them, so a scattered handful of changes costs a handful of
     * writes, and a buffer the renderer reallocates is refilled by marking
     * every slot (@ref mark_all).
     */
    class ALPHA_API draw_record_table
    {
    public:
        /** @brief One run of dirty slots: [@ref begin, @ref end). */
        struct range
        {
            uint32_t begin{0};
            uint32_t end{0};

            friend bool operator==(const range&, const range&) = default;
        };

        /**
         * @brief Makes room for slots [0, @p slots); new slots hold a
         *        default record and are dirty, since the buffer holds
         *        nothing at them yet: a write of a record equal to the
         *        default would leave them unfilled. Never shrinks.
         */
        void reserve_slots(std::size_t slots);

        /** @brief Number of slots. */
        std::size_t slot_count() const noexcept
        {
            return m_records.size();
        }

        /**
         * @brief Stores @p record at @p slot, which must be below
         *        @ref slot_count, marking the slot dirty when it differs
         *        from what the slot held. Returns whether it did.
         */
        bool write(uint32_t slot, const gpu_draw_data& record);

        /** @brief The record at @p slot. */
        const gpu_draw_data& at(uint32_t slot) const noexcept
        {
            return m_records[slot];
        }

        /** @brief Every slot's record, in slot order: what the buffer holds. */
        std::span<const gpu_draw_data> records() const noexcept
        {
            return m_records;
        }

        /** @brief Marks every slot dirty. */
        void mark_all();

        /** @brief Number of dirty slots. */
        std::size_t dirty_count() const noexcept
        {
            return m_dirty_slots.size();
        }

        /**
         * @brief Replaces @p out with the dirty slots as ascending ranges,
         *        runs at most @p merge_gap clean slots apart merged into
         *        one, and leaves every slot clean.
         */
        void take_dirty_ranges(std::vector<range>& out, uint32_t merge_gap);

    private:
        std::vector<gpu_draw_data> m_records;
        // Whether each slot is in m_dirty_slots, and the dirty slots in
        // the order they were marked.
        std::vector<uint8_t> m_dirty;
        std::vector<uint32_t> m_dirty_slots;
    };
} // namespace rendering_engine
