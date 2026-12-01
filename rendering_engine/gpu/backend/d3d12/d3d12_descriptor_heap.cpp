// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_descriptor_heap.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    void d3d12_cpu_descriptor_heap::create(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type)
    {
        m_device = device;
        m_type = type;
        m_increment = device->GetDescriptorHandleIncrementSize(type);
    }

    void d3d12_cpu_descriptor_heap::destroy()
    {
        m_free.clear();
        m_heaps.clear();
        m_device = nullptr;
    }

    bool d3d12_cpu_descriptor_heap::grow()
    {
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type = m_type;
        desc.NumDescriptors = heap_size;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        com_ptr<ID3D12DescriptorHeap> heap;
        if (m_device == nullptr ||
            !d3d12_check(m_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)), "CreateDescriptorHeap (cpu)"))
        {
            return false;
        }
        const SIZE_T start = heap->GetCPUDescriptorHandleForHeapStart().ptr;
        // Handed out lowest first: the free list is a stack.
        for (uint32_t i = heap_size; i > 0; --i)
        {
            m_free.push_back(start + static_cast<SIZE_T>(i - 1) * m_increment);
        }
        m_heaps.push_back(std::move(heap));
        return true;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE d3d12_cpu_descriptor_heap::allocate()
    {
        if (m_free.empty() && !grow())
        {
            return D3D12_CPU_DESCRIPTOR_HANDLE{0};
        }
        const SIZE_T ptr = m_free.back();
        m_free.pop_back();
        return D3D12_CPU_DESCRIPTOR_HANDLE{ptr};
    }

    void d3d12_cpu_descriptor_heap::free(D3D12_CPU_DESCRIPTOR_HANDLE handle)
    {
        if (handle.ptr != 0)
        {
            m_free.push_back(handle.ptr);
        }
    }
} // namespace rendering_engine::gpu::backend::d3d12
