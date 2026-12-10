// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>

#include <algorithm>
#include <string>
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
        m_releases.release_all();
        m_free_lists.clear();
        m_recording.clear();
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
        m_releases.release_completed(completed_fence_value());
    }

    uint64_t d3d12_frame::completed_fence_value() const noexcept
    {
        return m_fence ? m_fence->GetCompletedValue() : 0;
    }

    uint64_t d3d12_frame::signal()
    {
        if (!m_queue || !m_fence)
        {
            return 0;
        }
        const uint64_t value = m_next_value++;
        if (!d3d12_check(m_queue->Signal(m_fence.Get(), value), "ID3D12CommandQueue::Signal"))
        {
            return 0;
        }
        return value;
    }

    bool d3d12_frame::begin()
    {
        slot& current = m_slots[m_slot];
        if (!wait_for(current.fence_value))
        {
            return false;
        }
        // Allocators whose lists still record stay in use, moved to the
        // front; every other one this slot used is reset.
        uint32_t kept = 0;
        for (uint32_t i = 0; i < current.allocators_used; ++i)
        {
            ID3D12CommandAllocator* allocator = current.allocators[i].Get();
            bool recording = false;
            for (const auto& [list, used] : m_recording)
            {
                recording = recording || used.allocator == allocator;
            }
            if (recording)
            {
                std::swap(current.allocators[i], current.allocators[kept++]);
            }
            else
            {
                d3d12_check(allocator->Reset(), "ID3D12CommandAllocator::Reset");
            }
        }
        current.allocators_used = kept;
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
            m_slots[m_slot].fence_value = std::max(m_slots[m_slot].fence_value, value);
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
            const std::wstring name =
                L"frame slot " + std::to_wstring(m_slot) + L" allocator " + std::to_wstring(current.allocators.size());
            allocator->SetName(name.c_str());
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
            m_recording[list.Get()] = recording_list{allocator, m_slot, m_releases.list_opened()};
            return list.Get();
        }
        ID3D12GraphicsCommandList* list = m_free_lists.back();
        m_free_lists.pop_back();
        if (!d3d12_check(list->Reset(allocator, nullptr), "ID3D12GraphicsCommandList::Reset"))
        {
            m_free_lists.push_back(list);
            return nullptr;
        }
        m_recording[list] = recording_list{allocator, m_slot, m_releases.list_opened()};
        return list;
    }

    bool d3d12_frame::execute(ID3D12GraphicsCommandList* list)
    {
        if (list == nullptr)
        {
            return false;
        }
        uint32_t slot = m_slot;
        uint64_t serial = 0;
        if (const auto it = m_recording.find(list); it != m_recording.end())
        {
            slot = it->second.slot;
            serial = it->second.serial;
            m_recording.erase(it);
        }
        const bool closed = d3d12_check(list->Close(), "ID3D12GraphicsCommandList::Close");
        // What the list may use is released once the fence passes the
        // signal after it; unexecuted, once it passes the next one.
        uint64_t released_after = m_next_value;
        if (closed && m_queue != nullptr)
        {
            ID3D12CommandList* lists[] = {list};
            m_queue->ExecuteCommandLists(1, lists);
            // The slot's allocator is reset once the fence passes this
            // execution, which, outside a frame (a load or a bake), the
            // next end of the slot does not cover.
            const uint64_t value = m_next_value++;
            if (d3d12_check(m_queue->Signal(m_fence.Get(), value), "ID3D12CommandQueue::Signal"))
            {
                m_slots[slot].fence_value = std::max(m_slots[slot].fence_value, value);
            }
            released_after = value;
        }
        m_releases.list_left(serial, released_after);
        recycle(list, closed);
        return closed;
    }

    bool d3d12_frame::execute(std::span<ID3D12GraphicsCommandList* const> lists)
    {
        bool closed = true;
        std::vector<ID3D12CommandList*> native;
        std::vector<uint32_t> slots;
        std::vector<uint64_t> serials;
        native.reserve(lists.size());
        for (ID3D12GraphicsCommandList* list : lists)
        {
            if (list == nullptr)
            {
                continue;
            }
            uint32_t slot = m_slot;
            if (const auto it = m_recording.find(list); it != m_recording.end())
            {
                slot = it->second.slot;
                serials.push_back(it->second.serial);
                m_recording.erase(it);
            }
            slots.push_back(slot);
            const bool list_closed = d3d12_check(list->Close(), "ID3D12GraphicsCommandList::Close");
            closed = list_closed && closed;
            native.push_back(list);
            recycle(list, list_closed);
        }
        uint64_t released_after = m_next_value;
        if (closed && !native.empty() && m_queue != nullptr)
        {
            m_queue->ExecuteCommandLists(static_cast<UINT>(native.size()), native.data());
            // As for one list: every slot whose allocators recorded these
            // waits for this execution before resetting them.
            const uint64_t value = m_next_value++;
            if (d3d12_check(m_queue->Signal(m_fence.Get(), value), "ID3D12CommandQueue::Signal"))
            {
                for (const uint32_t slot : slots)
                {
                    m_slots[slot].fence_value = std::max(m_slots[slot].fence_value, value);
                }
            }
            released_after = value;
        }
        for (const uint64_t serial : serials)
        {
            m_releases.list_left(serial, released_after);
        }
        return closed && !native.empty();
    }

    void d3d12_frame::discard(ID3D12GraphicsCommandList* list)
    {
        if (list == nullptr)
        {
            return;
        }
        if (const auto it = m_recording.find(list); it != m_recording.end())
        {
            m_releases.list_left(it->second.serial, m_next_value);
            m_recording.erase(it);
        }
        recycle(list, SUCCEEDED(list->Close()));
    }

    void d3d12_frame::recycle(ID3D12GraphicsCommandList* list, bool closed)
    {
        if (closed)
        {
            m_free_lists.push_back(list);
            return;
        }
        // Never executed, so nothing in flight holds it.
        std::erase_if(m_lists, [list](const com_ptr<ID3D12GraphicsCommandList>& held) { return held.Get() == list; });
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
        m_releases.defer([held = std::move(object)]() mutable { held.Reset(); }, m_next_value);
    }

    void d3d12_frame::defer(std::function<void()> release)
    {
        if (!release)
        {
            return;
        }
        if (!m_fence)
        {
            release();
            return;
        }
        m_releases.defer(std::move(release), m_next_value);
    }
} // namespace rendering_engine::gpu::backend::d3d12
