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
} // namespace rendering_engine::gpu::backend::d3d12
