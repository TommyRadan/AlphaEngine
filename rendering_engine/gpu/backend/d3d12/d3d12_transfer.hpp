// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_transfer.hpp
 * @brief @c d3d12_transfer: uploads into device-local buffers and
 *        textures, through staging memory and a command list that runs
 *        ahead of the frame's work.
 *
 * Internal to the backend. Data is copied into an upload-heap staging
 * page (4 MiB, or a page of its own for a larger upload) and the copy is
 * recorded into the transfer command list, which the device executes
 * before every submission, so the frame that reads a resource finds it
 * written. A page is reused once the fence passes the value signalled
 * after the batch that used it. The resource's moves into the copy
 * destination state and back to rest are recorded around each copy by
 * the device, from a tracker of the transfer list's own.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>

namespace D3D12MA
{
    class Allocator;
    class Allocation;
} // namespace D3D12MA

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_frame;

    class d3d12_transfer
    {
    public:
        /** @brief Staging memory the copy reads: @c size bytes at @c offset in @c resource, mapped at @c data. */
        struct staging
        {
            ID3D12Resource* resource{nullptr};
            uint64_t offset{0};
            std::byte* data{nullptr};
        };

        void create(ID3D12Device* device, D3D12MA::Allocator* allocator, d3d12_frame& frame);
        void destroy();

        /**
         * @brief @p size bytes of staging memory aligned to @p alignment, for
         *        the copy recorded next. @return false when none could be had.
         */
        bool stage(size_t size, size_t alignment, staging& out);

        /** @brief The open transfer list, opened on first use; null when it cannot be. */
        ID3D12GraphicsCommandList* list();

        /** @brief Whether anything is recorded and not yet executed. */
        bool pending() const noexcept
        {
            return m_list != nullptr;
        }

        /**
         * @brief Executes the transfer list, ahead of whatever the queue
         *        runs next, and signals the fence that retires its pages.
         */
        void flush();

        /** @brief Returns the pages whose batches the GPU has finished. */
        void retire();

    private:
        struct page
        {
            ID3D12Resource* resource{nullptr};
            D3D12MA::Allocation* allocation{nullptr};
            std::byte* data{nullptr};
            uint64_t size{0};
            uint64_t used{0};
            uint64_t fence_value{0};
        };

        bool add_page(uint64_t size);
        void release(page& p);

        ID3D12Device* m_device{nullptr};
        D3D12MA::Allocator* m_allocator{nullptr};
        d3d12_frame* m_frame{nullptr};
        ID3D12GraphicsCommandList* m_list{nullptr};
        // The page the open batch writes into is the back one; the rest
        // wait for the fence value of the batch that last used them.
        std::deque<page> m_pages;
        std::vector<page> m_free;
    };
} // namespace rendering_engine::gpu::backend::d3d12
