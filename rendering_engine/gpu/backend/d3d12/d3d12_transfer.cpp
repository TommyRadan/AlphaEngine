// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_transfer.hpp>

#include <algorithm>

#include <D3D12MemAlloc.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        constexpr uint64_t page_size = uint64_t{4} << 20;

        uint64_t align_up(uint64_t value, uint64_t alignment)
        {
            return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
        }
    } // namespace

    void d3d12_transfer::create(ID3D12Device* device, D3D12MA::Allocator* allocator, d3d12_frame& frame)
    {
        m_device = device;
        m_allocator = allocator;
        m_frame = &frame;
    }

    void d3d12_transfer::destroy()
    {
        if (m_list != nullptr)
        {
            m_frame->discard(m_list);
            m_list = nullptr;
        }
        for (page& p : m_pages)
        {
            release(p);
        }
        for (page& p : m_free)
        {
            release(p);
        }
        m_pages.clear();
        m_free.clear();
    }

    void d3d12_transfer::release(page& p)
    {
        if (p.resource != nullptr)
        {
            p.resource->Unmap(0, nullptr);
            p.resource->Release();
            p.resource = nullptr;
        }
        if (p.allocation != nullptr)
        {
            p.allocation->Release();
            p.allocation = nullptr;
        }
    }

    bool d3d12_transfer::add_page(uint64_t size)
    {
        // A free page large enough is reused before a new one is made.
        for (auto it = m_free.begin(); it != m_free.end(); ++it)
        {
            if (it->size >= size)
            {
                page reused = *it;
                m_free.erase(it);
                reused.used = 0;
                reused.fence_value = 0;
                m_pages.push_back(reused);
                return true;
            }
        }
        D3D12MA::ALLOCATION_DESC allocation_desc{};
        allocation_desc.HeapType = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        page p{};
        p.size = size;
        if (!d3d12_check(m_allocator->CreateResource(&allocation_desc,
                                                     &desc,
                                                     D3D12_RESOURCE_STATE_GENERIC_READ,
                                                     nullptr,
                                                     &p.allocation,
                                                     IID_PPV_ARGS(&p.resource)),
                         "D3D12MA::Allocator::CreateResource (staging)"))
        {
            return false;
        }
        p.resource->SetName(L"staging page");
        void* mapped = nullptr;
        const D3D12_RANGE nothing_read{0, 0};
        if (!d3d12_check(p.resource->Map(0, &nothing_read, &mapped), "ID3D12Resource::Map (staging)"))
        {
            release(p);
            return false;
        }
        p.data = static_cast<std::byte*>(mapped);
        m_pages.push_back(p);
        return true;
    }

    bool d3d12_transfer::stage(size_t size, size_t alignment, staging& out)
    {
        if (m_allocator == nullptr || size == 0)
        {
            return false;
        }
        retire();
        page* current = m_pages.empty() ? nullptr : &m_pages.back();
        uint64_t offset = current != nullptr ? align_up(current->used, alignment) : 0;
        if (current == nullptr || current->fence_value != 0 || offset + size > current->size)
        {
            if (!add_page(std::max<uint64_t>(page_size, align_up(size, 65536))))
            {
                return false;
            }
            current = &m_pages.back();
            offset = 0;
        }
        current->used = offset + size;
        out.resource = current->resource;
        out.offset = offset;
        out.data = current->data + offset;
        return true;
    }

    ID3D12GraphicsCommandList* d3d12_transfer::list()
    {
        if (m_list == nullptr && m_frame != nullptr)
        {
            m_list = m_frame->open_list();
        }
        return m_list;
    }

    void d3d12_transfer::flush()
    {
        if (m_list == nullptr)
        {
            return;
        }
        m_frame->execute(m_list);
        m_list = nullptr;
        const uint64_t value = m_frame->signal();
        for (page& p : m_pages)
        {
            if (p.fence_value == 0)
            {
                p.fence_value = value;
            }
        }
    }

    void d3d12_transfer::retire()
    {
        if (m_frame == nullptr)
        {
            return;
        }
        const uint64_t completed = m_frame->completed_fence_value();
        while (!m_pages.empty() && m_pages.front().fence_value != 0 && m_pages.front().fence_value <= completed)
        {
            page done = m_pages.front();
            m_pages.pop_front();
            if (done.size > page_size || m_free.size() >= 8)
            {
                release(done);
            }
            else
            {
                m_free.push_back(done);
            }
        }
    }
} // namespace rendering_engine::gpu::backend::d3d12
