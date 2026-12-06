// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file slab_allocator.hpp
 * @brief The bookkeeping of small, long-lived blocks a backend places in
 *        shared pages instead of making a buffer for each.
 *
 * The Metal backend writes each bind group's arguments into a block of
 * host-visible memory the group keeps for its life; a buffer per group
 * costs a driver call, and much more under the driver's validation. Blocks
 * are handed out in size classes, powers of two from the smallest slot
 * size up to the largest, each class carving its blocks from pages of its
 * own and reusing freed ones first; a request larger than the largest slot
 * has a buffer of its own, as the caller decides. Every block's offset is
 * a multiple of its class's size, so of the smallest slot size too.
 *
 * Freeing is immediate: a caller whose block the GPU may still read frees
 * it once the frame that read it has completed. It is used on one thread.
 * It owns no memory and runs without a device; it is unit-tested.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace rendering_engine::gpu
{
    class slab_allocator
    {
    public:
        /** @brief A block: the page it is in, by index, and its offset and size there. */
        struct block
        {
            size_t page{0};
            size_t offset{0};
            size_t size{0};
            /// The page is new: the caller makes its memory, at index @c page.
            bool new_page{false};
        };

        /**
         * @brief Pages of @p page_size bytes, blocks from @p min_block to
         *        @p max_block bytes (powers of two, @p max_block at most
         *        @p page_size); no page made yet.
         */
        slab_allocator(size_t page_size, size_t min_block, size_t max_block);

        /** @brief A block of at least @p size bytes; nothing when @p size is 0 or above the largest block. */
        std::optional<block> allocate(size_t size);

        /** @brief Gives @p freed, from @ref allocate, back for reuse. */
        void free(const block& freed);

        /** @brief Forgets every page and block, as the memory behind them goes. */
        void reset();

        /** @brief How many pages were made. */
        size_t page_count() const noexcept
        {
            return m_page_count;
        }

    private:
        struct size_class
        {
            size_t size{0};
            std::vector<block> free;
            // The page blocks are carved from, and how far it is carved.
            std::optional<size_t> page;
            size_t carved{0};
        };

        size_class* class_for(size_t size);

        size_t m_page_size{0};
        std::vector<size_class> m_classes;
        size_t m_page_count{0};
    };
} // namespace rendering_engine::gpu
