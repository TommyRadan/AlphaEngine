// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file range_allocator.hpp
 * @brief Suballocation of aligned byte ranges from one fixed-size span: the
 *        bookkeeping behind the mesh arena's shared vertex and index
 *        buffers, with no device.
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>

#include <core/export.hpp>

namespace rendering_engine
{
    /**
     * @brief Hands out aligned, non-overlapping ranges of a span of
     *        @ref capacity bytes and takes them back.
     *
     * The free space is kept as a set of maximal ranges ordered by offset,
     * so a freed range merges with its free neighbours at once and the
     * span never fragments into adjacent free pieces. An allocation takes
     * the lowest-offset free range that holds it once aligned (first fit),
     * which keeps the used part of the span packed toward its start; the
     * result depends only on the order of the calls. Every offset is a
     * multiple of the alignment asked for, which need not be a power of
     * two (a vertex stride of 12 bytes is one).
     */
    class ALPHA_API range_allocator
    {
    public:
        /** @brief One allocated range: @ref size bytes from @ref offset. */
        struct range
        {
            uint64_t offset{0};
            uint64_t size{0};
        };

        range_allocator() = default;

        /** @brief An allocator over @p capacity free bytes. */
        explicit range_allocator(uint64_t capacity);

        /**
         * @brief Allocates @p size bytes at an offset that is a multiple of
         *        @p alignment (at least 1), or nothing when no free range
         *        holds them. A zero @p size allocates nothing.
         */
        std::optional<range> allocate(uint64_t size, uint64_t alignment = 1);

        /**
         * @brief Returns @p allocated, which an earlier @ref allocate of
         *        this allocator handed out and has not been freed since.
         */
        void free(range allocated);

        /**
         * @brief Extends the span to @p capacity bytes, the new bytes past
         *        the old end free (merged with a free range that reached the
         *        old end); every range handed out keeps its offset. A
         *        capacity no larger than the current one changes nothing.
         */
        void grow(uint64_t capacity);

        /** @brief Bytes the allocator manages. */
        uint64_t capacity() const noexcept
        {
            return m_capacity;
        }

        /** @brief Bytes currently allocated, alignment padding included. */
        uint64_t used() const noexcept
        {
            return m_used;
        }

        /** @brief Size of the largest free range. */
        uint64_t largest_free() const noexcept;

        /** @brief Number of separate free ranges. */
        std::size_t free_range_count() const noexcept
        {
            return m_free.size();
        }

    private:
        uint64_t m_capacity{0};
        uint64_t m_used{0};
        // Free ranges, by offset to size; no two touch.
        std::map<uint64_t, uint64_t> m_free;
        // Allocated ranges, by the offset handed out to the start of the
        // block they took (the padding the alignment cost lies before the
        // offset), so free returns the padding too.
        std::map<uint64_t, uint64_t> m_block_start;
    };
} // namespace rendering_engine
