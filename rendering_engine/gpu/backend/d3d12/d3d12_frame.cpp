// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>

#include <algorithm>
#include <utility>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    d3d12_frame::~d3d12_frame()
    {
        destroy();
    }

    bool d3d12_frame::create(ID3D12Device* device, ID3D12CommandQueue* queue, uint32_t frames_in_flight)
    {
        m_device = device;
        m_queue = queue;
        m_failed = false;
        m_slots.assign(std::max(frames_in_flight, 1u), slot{});
        m_slot = 0;
        if (!d3d12_check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "CreateFence"))
        {
            return false;
        }
        m_next_value = 1;
        m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (m_event == nullptr)
        {
            LOG_ERR("d3d12: CreateEvent failed for the frame fence");
            return false;
        }
        return true;
    }

    void d3d12_frame::destroy()
    {
        if (m_fence && !m_failed)
        {
            wait_idle();
        }
        m_releases.clear();
        m_free_lists.clear();
        m_lists.clear();
        m_slots.clear();
        m_fence.Reset();
        if (m_event != nullptr)
        {
            CloseHandle(m_event);
            m_event = nullptr;
        }
        m_device = nullptr;
        m_queue = nullptr;
    }

    bool d3d12_frame::wait_for(uint64_t value)
    {
        if (!m_fence || value == 0)
        {
            return !m_failed;
        }
        const uint64_t completed = m_fence->GetCompletedValue();
        if (completed == UINT64_MAX)
        {
            // A removed device reports every fence as signalled with the
            // largest value.
            m_failed = true;
            return false;
        }
        if (completed >= value)
        {
            return true;
        }
        if (!d3d12_check(m_fence->SetEventOnCompletion(value, m_event), "ID3D12Fence::SetEventOnCompletion"))
        {
            m_failed = true;
            return false;
        }
        WaitForSingleObject(m_event, INFINITE);
        if (m_fence->GetCompletedValue() == UINT64_MAX)
        {
            m_failed = true;
            return false;
        }
        return true;
    }

    void d3d12_frame::release_completed()
    {
        const uint64_t completed = m_fence ? m_fence->GetCompletedValue() : 0;
        while (!m_releases.empty() && m_releases.front().fence_value <= completed)
        {
            m_releases.pop_front();
        }
    }

    bool d3d12_frame::begin()
    {
        slot& current = m_slots[m_slot];
        if (!wait_for(current.fence_value))
        {
            return false;
        }
        for (uint32_t i = 0; i < current.allocators_used; ++i)
        {
            d3d12_check(current.allocators[i]->Reset(), "ID3D12CommandAllocator::Reset");
        }
        current.allocators_used = 0;
        release_completed();
        return true;
    }

    void d3d12_frame::end()
    {
        if (!m_queue || !m_fence)
        {
            return;
        }
        const uint64_t value = m_next_value++;
        if (d3d12_check(m_queue->Signal(m_fence.Get(), value), "ID3D12CommandQueue::Signal"))
        {
            m_slots[m_slot].fence_value = value;
        }
        m_slot = (m_slot + 1) % static_cast<uint32_t>(m_slots.size());
    }

    ID3D12GraphicsCommandList* d3d12_frame::open_list()
    {
        slot& current = m_slots[m_slot];
        if (current.allocators_used == current.allocators.size())
        {
            com_ptr<ID3D12CommandAllocator> allocator;
            if (!d3d12_check(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)),
                             "CreateCommandAllocator"))
            {
                return nullptr;
            }
            current.allocators.push_back(std::move(allocator));
        }
        ID3D12CommandAllocator* allocator = current.allocators[current.allocators_used++].Get();
        if (m_free_lists.empty())
        {
            com_ptr<ID3D12GraphicsCommandList> list;
            if (!d3d12_check(m_device->CreateCommandList(
                                 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list)),
                             "CreateCommandList"))
            {
                return nullptr;
            }
            m_lists.push_back(list);
            return list.Get();
        }
        ID3D12GraphicsCommandList* list = m_free_lists.back();
        m_free_lists.pop_back();
        if (!d3d12_check(list->Reset(allocator, nullptr), "ID3D12GraphicsCommandList::Reset"))
        {
            m_free_lists.push_back(list);
            return nullptr;
        }
        return list;
    }

    bool d3d12_frame::execute(ID3D12GraphicsCommandList* list)
    {
        if (list == nullptr)
        {
            return false;
        }
        const bool closed = d3d12_check(list->Close(), "ID3D12GraphicsCommandList::Close");
        if (closed)
        {
            ID3D12CommandList* lists[] = {list};
            m_queue->ExecuteCommandLists(1, lists);
        }
        m_free_lists.push_back(list);
        return closed;
    }

    void d3d12_frame::discard(ID3D12GraphicsCommandList* list)
    {
        if (list == nullptr)
        {
            return;
        }
        list->Close();
        m_free_lists.push_back(list);
    }

    bool d3d12_frame::wait_idle()
    {
        if (!m_queue || !m_fence)
        {
            return false;
        }
        const uint64_t value = m_next_value++;
        if (!d3d12_check(m_queue->Signal(m_fence.Get(), value), "ID3D12CommandQueue::Signal"))
        {
            return false;
        }
        if (!wait_for(value))
        {
            return false;
        }
        release_completed();
        return true;
    }

    void d3d12_frame::defer_release(com_ptr<IUnknown> object)
    {
        if (!object)
        {
            return;
        }
        m_releases.push_back(pending_release{m_next_value, std::move(object)});
    }
} // namespace rendering_engine::gpu::backend::d3d12
