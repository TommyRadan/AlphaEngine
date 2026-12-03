// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_records.hpp
 * @brief The CPU side of a material template's record table: one
 *        fixed-size record per material instance, at a slot the instance
 *        keeps for its lifetime.
 *
 * A template whose instances draw by index (see material_template.hpp)
 * keeps every instance's parameters, and the bindless indices of its
 * textures, in one storage buffer a shader indexes by the instance's
 * slot. This is the bookkeeping behind that buffer, device-free so it is
 * unit-testable: the slots, handed out lowest first and reused once
 * released, and a copy of every record's bytes, which the template
 * uploads whole when the buffer has to grow.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine
{
    /** @brief The records of one template's instances, by slot. */
    class ALPHA_API material_records
    {
    public:
        /** @brief A table of records of @p stride bytes, a multiple of 16 (a std430 array of structs). */
        explicit material_records(std::size_t stride);

        /**
         * @brief The lowest free slot, its record zeroed. The table grows
         *        to hold it.
         */
        uint32_t allocate();

        /** @brief Frees @p slot for a later @ref allocate; a slot that is not allocated is left alone. */
        void release(uint32_t slot);

        /**
         * @brief Writes @p bytes (at most @ref stride; the rest of the
         *        record is zeroed) as @p slot's record. True when the record
         *        changed.
         */
        bool write(uint32_t slot, std::span<const std::byte> bytes);

        /** @brief @p slot's record. */
        std::span<const std::byte> record(uint32_t slot) const;

        /** @brief Every record up to @ref slot_count, in slot order. */
        std::span<const std::byte> bytes() const noexcept
        {
            return m_bytes;
        }

        /** @brief The size of one record. */
        std::size_t stride() const noexcept
        {
            return m_stride;
        }

        /** @brief Slots the table holds: one past the highest ever handed out. */
        uint32_t slot_count() const noexcept
        {
            return static_cast<uint32_t>(m_allocated.size());
        }

        /** @brief Slots allocated and not yet released. */
        uint32_t live() const noexcept
        {
            return m_live;
        }

    private:
        std::size_t m_stride;
        std::vector<std::byte> m_bytes;
        // Whether each slot is allocated, and the released ones, a
        // min-heap so the lowest is handed out first.
        std::vector<bool> m_allocated;
        std::vector<uint32_t> m_free;
        uint32_t m_live{0};
    };
} // namespace rendering_engine
