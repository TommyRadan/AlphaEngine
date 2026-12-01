// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_descriptor_heap.hpp
 * @brief @c d3d12_cpu_descriptor_heap: the non-shader-visible descriptor
 *        heaps render-target and depth-stencil views (and, later, the
 *        staging copies of shader views) are written into.
 *
 * Internal to the backend. Descriptors are handed out one at a time from
 * a chain of fixed-size heaps, a new heap added when every one is full,
 * and returned to a free list; a CPU descriptor is only read when a
 * command (a clear, @c OMSetRenderTargets, a copy into a shader-visible
 * heap) records it, so it may be freed as soon as the view it describes
 * is no longer recorded.
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_cpu_descriptor_heap
    {
    public:
        /** @brief Descriptors in each heap of the chain. */
        static constexpr uint32_t heap_size = 256;

        void create(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type);
        void destroy();

        /** @brief A free descriptor, or a null handle (@c ptr 0) when no heap could be created. */
        D3D12_CPU_DESCRIPTOR_HANDLE allocate();

        /** @brief Returns @p handle, from @ref allocate, to the free list. A null handle is ignored. */
        void free(D3D12_CPU_DESCRIPTOR_HANDLE handle);

    private:
        bool grow();

        ID3D12Device* m_device{nullptr};
        D3D12_DESCRIPTOR_HEAP_TYPE m_type{D3D12_DESCRIPTOR_HEAP_TYPE_RTV};
        uint32_t m_increment{0};
        std::vector<com_ptr<ID3D12DescriptorHeap>> m_heaps;
        std::vector<SIZE_T> m_free;
    };

    /**
     * @brief A block of descriptors in a @ref d3d12_gpu_descriptor_heap: @c count
     *        descriptors from @c index.
     */
    struct d3d12_descriptor_range
    {
        uint32_t index{0};
        uint32_t count{0};

        bool valid() const noexcept
        {
            return count != 0;
        }
    };

    /**
     * @brief The shader-visible heap of one type (CBV/SRV/UAV or sampler) the
     *        command lists bind, and the allocator of its blocks.
     *
     * A bind group's descriptor table is a block of consecutive descriptors
     * here, written once from CPU descriptors and bound by its GPU address.
     * Blocks are handed out first-fit from a free list that merges
     * neighbours as they are returned; a block that a recorded command may
     * still read is returned through the frame's deferred release.
     */
    class d3d12_gpu_descriptor_heap
    {
    public:
        bool create(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity, const wchar_t* name);
        void destroy();

        /** @brief @p count consecutive descriptors, or an invalid range when the heap is full. */
        d3d12_descriptor_range allocate(uint32_t count);

        void free(d3d12_descriptor_range range);

        D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t index) const noexcept
        {
            return D3D12_CPU_DESCRIPTOR_HANDLE{m_cpu_start + static_cast<SIZE_T>(index) * m_increment};
        }

        D3D12_GPU_DESCRIPTOR_HANDLE gpu(uint32_t index) const noexcept
        {
            return D3D12_GPU_DESCRIPTOR_HANDLE{m_gpu_start + static_cast<UINT64>(index) * m_increment};
        }

        ID3D12DescriptorHeap* heap() const noexcept
        {
            return m_heap.Get();
        }

        uint32_t capacity() const noexcept
        {
            return m_capacity;
        }

        uint32_t used() const noexcept
        {
            return m_used;
        }

    private:
        com_ptr<ID3D12DescriptorHeap> m_heap;
        SIZE_T m_cpu_start{0};
        UINT64 m_gpu_start{0};
        uint32_t m_increment{0};
        uint32_t m_capacity{0};
        uint32_t m_used{0};
        // Free blocks by first index, mapped to their length.
        std::map<uint32_t, uint32_t> m_free;
    };
} // namespace rendering_engine::gpu::backend::d3d12
