// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_descriptor_heap.hpp>

#include <iterator>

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

    bool d3d12_gpu_descriptor_heap::create(ID3D12Device* device,
                                           D3D12_DESCRIPTOR_HEAP_TYPE type,
                                           uint32_t capacity,
                                           const wchar_t* name)
    {
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type = type;
        desc.NumDescriptors = capacity;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (!d3d12_check(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_heap)), "CreateDescriptorHeap (gpu)"))
        {
            return false;
        }
        m_heap->SetName(name);
        m_cpu_start = m_heap->GetCPUDescriptorHandleForHeapStart().ptr;
        m_gpu_start = m_heap->GetGPUDescriptorHandleForHeapStart().ptr;
        m_increment = device->GetDescriptorHandleIncrementSize(type);
        m_capacity = capacity;
        m_used = 0;
        m_free.clear();
        m_free.emplace(0u, capacity);
        return true;
    }

    void d3d12_gpu_descriptor_heap::destroy()
    {
        m_free.clear();
        m_heap.Reset();
        m_capacity = 0;
        m_used = 0;
    }

    d3d12_descriptor_range d3d12_gpu_descriptor_heap::allocate(uint32_t count)
    {
        if (count == 0)
        {
            return {};
        }
        for (auto it = m_free.begin(); it != m_free.end(); ++it)
        {
            if (it->second < count)
            {
                continue;
            }
            const uint32_t index = it->first;
            const uint32_t remaining = it->second - count;
            m_free.erase(it);
            if (remaining != 0)
            {
                m_free.emplace(index + count, remaining);
            }
            m_used += count;
            return d3d12_descriptor_range{index, count};
        }
        return {};
    }

    void d3d12_gpu_descriptor_heap::free(d3d12_descriptor_range range)
    {
        if (!range.valid() || m_capacity == 0)
        {
            return;
        }
        m_used -= range.count;
        uint32_t index = range.index;
        uint32_t count = range.count;
        auto next = m_free.lower_bound(index);
        if (next != m_free.begin())
        {
            auto previous = std::prev(next);
            if (previous->first + previous->second == index)
            {
                index = previous->first;
                count += previous->second;
                m_free.erase(previous);
            }
        }
        if (next != m_free.end() && index + count == next->first)
        {
            count += next->second;
            m_free.erase(next);
        }
        m_free.emplace(index, count);
    }
} // namespace rendering_engine::gpu::backend::d3d12
