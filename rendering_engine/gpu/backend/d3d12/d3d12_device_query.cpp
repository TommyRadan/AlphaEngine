// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_query.cpp
 * @brief @c d3d12_device's timestamp queries.
 *
 * A query set is a timestamp query heap and a read-back buffer: every
 * timestamp a list writes is resolved into the buffer right after it, in
 * the same list, and @c resolve_queries reads the buffer once the fence
 * has passed the frame that wrote each query asked for. The ticks count
 * at the direct queue's timestamp frequency
 * (@c device_limits::timestamp_period_ns).
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <cstring>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    query_set d3d12_device::create_query_set(const query_set_descriptor& descriptor)
    {
        if (descriptor.count == 0)
        {
            LOG_ERR("d3d12: create_query_set: a query set needs at least one query");
            return {};
        }
        d3d12_query_set record{};
        record.count = descriptor.count;
        D3D12_QUERY_HEAP_DESC desc{};
        desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        desc.Count = descriptor.count;
        if (!check(m_device->CreateQueryHeap(&desc, IID_PPV_ARGS(&record.heap)), "CreateQueryHeap"))
        {
            return {};
        }
        buffer_descriptor readback{};
        readback.size = static_cast<size_t>(descriptor.count) * sizeof(uint64_t);
        readback.usage = buffer_usage_copy_dst;
        readback.hint = buffer_usage_hint::stream_data;
        record.readback = create_buffer(readback);
        if (!record.readback.valid())
        {
            record.heap->Release();
            return {};
        }
        set_debug_name(record.readback, "timestamp read-back");
        record.written.assign(descriptor.count, 0);
        return query_set{m_query_sets.insert(std::move(record))};
    }

    void d3d12_device::destroy(query_set handle)
    {
        d3d12_query_set* record = m_query_sets.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        destroy(record->readback);
        ID3D12QueryHeap* heap = record->heap;
        m_frame.defer(
            [heap]
            {
                if (heap != nullptr)
                {
                    heap->Release();
                }
            });
        m_query_sets.remove(handle.id);
    }

    void d3d12_device::write_timestamp(ID3D12GraphicsCommandList* list,
                                       resource_state_tracker& states,
                                       query_set set,
                                       uint32_t index)
    {
        d3d12_query_set* record = m_query_sets.lookup(set.id);
        d3d12_buffer* readback = record != nullptr ? m_buffers.lookup(record->readback.id) : nullptr;
        if (record == nullptr || readback == nullptr || index >= record->count)
        {
            return;
        }
        list->EndQuery(record->heap, D3D12_QUERY_TYPE_TIMESTAMP, index);
        states.use_buffer(record->readback.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        record_transitions(list, states);
        list->ResolveQueryData(record->heap,
                               D3D12_QUERY_TYPE_TIMESTAMP,
                               index,
                               1,
                               readback->resource,
                               static_cast<UINT64>(index) * sizeof(uint64_t));
        record->written[index] = m_frame.next_fence_value();
    }

    bool d3d12_device::resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks)
    {
        const d3d12_query_set* record = m_query_sets.lookup(set.id);
        if (record == nullptr || out_ticks == nullptr || count == 0 || m_removed)
        {
            return false;
        }
        if (first > record->count || count > record->count - first)
        {
            LOG_WRN("d3d12: resolve_queries: %u queries from %u exceed the %u-query set", count, first, record->count);
            return false;
        }
        const uint64_t completed = m_frame.completed_fence_value();
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (record->written[i] == 0 || record->written[i] > completed)
            {
                return false;
            }
        }
        const d3d12_buffer* readback = m_buffers.lookup(record->readback.id);
        if (readback == nullptr || readback->mapped == nullptr)
        {
            return false;
        }
        std::memcpy(
            out_ticks, readback->mapped + static_cast<size_t>(first) * sizeof(uint64_t), count * sizeof(uint64_t));
        return true;
    }
} // namespace rendering_engine::gpu::backend::d3d12
