// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file staging_pages.hpp
 * @brief The bookkeeping of a backend's staging memory: fixed-size pages
 *        that uploads are placed in, recycled once the transfer batch
 *        that reads them has completed.
 *
 * A backend that writes private memory through a staging copy and a blit
 * (the Metal backend) places each upload's bytes in a page of host-visible
 * memory rather than making a buffer per upload, which costs a driver call
 * each time, and much more under the driver's validation. Uploads go one
 * after another into the open page; a page that cannot hold the next one
 * stays pending and another opens. @ref close tags every pending page with
 * the serial of the transfer batch that copies from them, and a page whose
 * batch has completed (its serial at or below the completed serial an
 * @ref allocate is handed) opens again from its start. A new page is made
 * only when none is free, so the pages grow to what the transfers in
 * flight hold at once. An upload larger than a page has a buffer of its
 * own, as the caller decides.
 *
 * It is not thread-safe, and need not be: it is used on the thread that
 * uploads alone, and learns which batches have completed only through the
 * serial each @ref allocate is handed. The backend keeps that serial in an
 * atomic its batches' completion handlers raise from the driver's thread
 * (the Metal backend's @c m_transfer_completed), so nothing here is shared
 * with that thread.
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
    class staging_pages
    {
    public:
        /** @brief Where an upload's bytes go: a page, by its index, and the offset in it. */
        struct slice
        {
            size_t page{0};
            size_t offset{0};
            /// The page is new: the caller makes its memory, at index @c page.
            bool new_page{false};
        };

        /**
         * @brief Pages of @p page_size bytes, slices aligned to @p alignment
         *        (a power of two dividing @p page_size); none made yet.
         */
        staging_pages(size_t page_size, size_t alignment);

        /**
         * @brief Places @p size bytes, given that every transfer batch up
         *        to the serial @p completed has completed. Nothing when
         *        @p size is 0 or larger than a page.
         */
        std::optional<slice> allocate(size_t size, uint64_t completed);

        /**
         * @brief Hands every page written since the last close to the
         *        transfer batch of serial @p serial, which reads them; the
         *        next upload opens a page again.
         */
        void close(uint64_t serial);

        /** @brief Forgets every page, as the memory behind them goes. */
        void reset();

        /** @brief How many pages were made. */
        size_t page_count() const noexcept
        {
            return m_pages.size();
        }

        size_t page_size() const noexcept
        {
            return m_page_size;
        }

    private:
        // A page's serial while it is written: no batch has it yet.
        static constexpr uint64_t k_pending = UINT64_MAX;

        struct page
        {
            size_t used{0};
            uint64_t serial{0};
        };

        size_t m_page_size{0};
        size_t m_alignment{1};
        std::vector<page> m_pages;
        std::optional<size_t> m_open;
    };
} // namespace rendering_engine::gpu
