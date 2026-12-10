// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_buffer.cpp
 * @brief @c d3d12_device's buffers: creation in device-local or
 *        host-visible memory, writes, read-back and the per-frame upload
 *        ring.
 *
 * Static data lives in default-heap memory and is written through the
 * transfer list. Dynamic and stream data live in write-combined system
 * memory the GPU reads and writes too (a custom heap, not the upload heap,
 * whose resources may not change state), and a stream_data buffer only
 * ever copied into, a read-back target, in cached system memory. A
 * dynamic_data buffer keeps a copy per frame in flight, as on Vulkan, and
 * a write lands at once in every copy no frame in flight reads
 * (frame_regions.hpp).
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>

#include <D3D12MemAlloc.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_mesh_dispatch.hpp>
#include <rendering_engine/gpu/frame_regions.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        size_t align_up(size_t value, size_t alignment)
        {
            return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
        }

        void extend_gap(d3d12_buffer::region_gap& gap, size_t begin, size_t end)
        {
            if (gap.empty())
            {
                gap = {begin, end};
                return;
            }
            gap.begin = std::min(gap.begin, begin);
            gap.end = std::max(gap.end, end);
        }

        // A stream buffer that is only ever a copy destination is read back
        // by the host, so it lives in cached memory.
        bool is_readback(const buffer_descriptor& descriptor)
        {
            constexpr buffer_usage gpu_reads = buffer_usage_vertex | buffer_usage_index | buffer_usage_uniform |
                                               buffer_usage_storage | buffer_usage_indirect | buffer_usage_copy_src;
            return descriptor.hint == buffer_usage_hint::stream_data &&
                   (descriptor.usage & buffer_usage_copy_dst) != 0u && (descriptor.usage & gpu_reads) == 0u;
        }
    } // namespace

    bool d3d12_device::create_buffer_resource(d3d12_buffer& record, uint64_t bytes, const wchar_t* name)
    {
        D3D12MA::ALLOCATION_DESC allocation_desc{};
        bool mapped = false;
        if (record.hint == buffer_usage_hint::static_data)
        {
            allocation_desc.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        }
        else
        {
            allocation_desc.CustomPool = record.region_count == 1 && record.hint == buffer_usage_hint::stream_data &&
                                                 record.usage == buffer_usage_copy_dst
                                             ? m_readback_pool
                                             : m_host_pool;
            mapped = true;
        }
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if ((record.usage & buffer_usage_storage) != 0u)
        {
            desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }
        if (!check(m_allocator->CreateResource(&allocation_desc,
                                               &desc,
                                               D3D12_RESOURCE_STATE_COMMON,
                                               nullptr,
                                               &record.allocation,
                                               IID_PPV_ARGS(&record.resource)),
                   "D3D12MA::Allocator::CreateResource (buffer)"))
        {
            return false;
        }
        record.resource->SetName(name);
        record.address = record.resource->GetGPUVirtualAddress();
        record.memory_bytes = bytes;
        if (mapped)
        {
            void* data = nullptr;
            const D3D12_RANGE nothing_read{0, 0};
            if (!check(record.resource->Map(0, &nothing_read, &data), "ID3D12Resource::Map (buffer)"))
            {
                record.resource->Release();
                record.allocation->Release();
                record.resource = nullptr;
                record.allocation = nullptr;
                return false;
            }
            record.mapped = static_cast<std::byte*>(data);
        }
        return true;
    }

    buffer d3d12_device::create_buffer(const buffer_descriptor& descriptor)
    {
        if (descriptor.size == 0)
        {
            LOG_ERR("d3d12: create_buffer with a size of 0");
            return {};
        }
        d3d12_buffer record{};
        record.size = descriptor.size;
        record.usage = is_readback(descriptor) ? buffer_usage_copy_dst : descriptor.usage;
        record.hint = descriptor.hint;
        record.region_count = descriptor.hint == buffer_usage_hint::dynamic_data ? m_frame.frames_in_flight() : 1;
        record.created_fence = m_frame.next_fence_value();
        // Every copy starts where a constant-buffer or storage view may
        // point, and a constant-buffer view covers whole 256-byte blocks,
        // so the buffer is a whole number of them.
        record.region_stride = align_up(descriptor.size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
        const uint64_t bytes = record.region_stride * record.region_count;
        if (!create_buffer_resource(record, bytes, L"buffer"))
        {
            return {};
        }
        const buffer handle{m_buffers.insert(record)};

        // Out of COMMON into the read states a buffer rests in between
        // command lists, ahead of the first list that uses it.
        if (ID3D12GraphicsCommandList* list = m_transfer.list())
        {
            m_transfer_states.use_buffer(handle.id, resource_state::undefined, buffer_read_states, buffer_read_states);
            record_transitions(list, m_transfer_states);
        }

        if (descriptor.initial_data != nullptr)
        {
            d3d12_buffer* created = m_buffers.lookup(handle.id);
            if (created->mapped != nullptr)
            {
                for (uint32_t region = 0; region < created->region_count; ++region)
                {
                    std::memcpy(
                        created->mapped + region * created->region_stride, descriptor.initial_data, descriptor.size);
                }
            }
            else
            {
                upload_buffer_range(handle.id, *created, 0, descriptor.initial_data, descriptor.size);
            }
        }
        (categorize_buffer(record.usage) == buffer_memory_category::mesh ? m_memory.mesh_bytes
                                                                         : m_memory.buffer_bytes) += bytes;
        return handle;
    }

    void
    d3d12_device::upload_buffer_range(uint64_t key, d3d12_buffer& record, size_t offset, const void* data, size_t size)
    {
        d3d12_transfer::staging source{};
        ID3D12GraphicsCommandList* list = m_transfer.list();
        if (list == nullptr || !m_transfer.stage(size, 4, source))
        {
            LOG_ERR("d3d12: %zu bytes not written to a buffer (no staging memory)", size);
            return;
        }
        std::memcpy(source.data, data, size);
        m_transfer_states.use_buffer(key, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        record_transitions(list, m_transfer_states);
        list->CopyBufferRegion(record.resource, offset, source.resource, source.offset, size);
        m_transfer_states.rest_all();
        record_transitions(list, m_transfer_states);
    }

    void d3d12_device::destroy(buffer handle)
    {
        d3d12_buffer* record = m_buffers.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        (categorize_buffer(record->usage) == buffer_memory_category::mesh ? m_memory.mesh_bytes
                                                                          : m_memory.buffer_bytes) -=
            record->memory_bytes;
        ID3D12Resource* resource = record->resource;
        D3D12MA::Allocation* allocation = record->allocation;
        m_frame.defer(
            [resource, allocation]
            {
                if (resource != nullptr)
                {
                    resource->Release();
                }
                if (allocation != nullptr)
                {
                    allocation->Release();
                }
            });
        m_buffers.remove(handle.id);
    }

    void d3d12_device::write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset)
    {
        d3d12_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || data == nullptr || size == 0)
        {
            return;
        }
        if (offset > record->size || size > record->size - offset)
        {
            LOG_ERR(
                "d3d12: write_buffer: %zu bytes at offset %zu exceed the %zu-byte buffer", size, offset, record->size);
            return;
        }
        if (record->mapped == nullptr)
        {
            upload_buffer_range(buffer_handle.id, *record, offset, data, size);
            return;
        }
        if (record->region_count <= 1)
        {
            std::memcpy(record->mapped + offset, data, size);
            return;
        }
        // Into the current slot's copy, once no frame in flight reads it,
        // and into every other copy no frame in flight reads: each first
        // takes what it missed since it was last written (bar the span this
        // write replaces), then the new bytes; the copies left out now lag
        // by this span. A buffer made since the frames in flight were
        // submitted is read by none of them, so a write between frames (a
        // material made as a scene loads) waits for no frame still drawing.
        bool wait_first = false;
        uint32_t regions = host_write_regions(*record, wait_first);
        if (wait_first)
        {
            m_frame.wait_current_slot();
            regions = host_write_regions(*record, wait_first);
        }
        const uint32_t slot = m_frame.frame_slot();
        for (uint32_t region = 0; region < record->region_count; ++region)
        {
            if ((regions & (1u << region)) != 0u)
            {
                sync_host_region(*record, region, offset, offset + size);
            }
        }
        for (uint32_t region = 0; region < record->region_count; ++region)
        {
            if ((regions & (1u << region)) != 0u)
            {
                std::memcpy(record->mapped + record->region_offset(region) + offset, data, size);
            }
            else
            {
                extend_gap(record->gaps[region], offset, offset + size);
            }
        }
        record->latest_region = slot;
    }

    uint32_t d3d12_device::host_write_regions(const d3d12_buffer& record, bool& wait_first) const
    {
        std::array<uint64_t, max_frames_in_flight> stamps{};
        const uint32_t count = std::min<uint32_t>(record.region_count, max_frames_in_flight);
        for (uint32_t region = 0; region < count; ++region)
        {
            stamps[region] = m_frame.slot_fence_value(region);
        }
        const uint32_t slot = m_frame.frame_slot();
        const uint64_t completed = m_frame.completed_fence_value();
        wait_first = slot < count && region_in_flight(stamps[slot], record.created_fence, completed);
        return regions_to_write(std::span<const uint64_t>{stamps.data(), count}, slot, record.created_fence, completed);
    }

    void d3d12_device::sync_host_region(d3d12_buffer& record, uint32_t slot, size_t skip_begin, size_t skip_end)
    {
        if (record.region_count <= 1 || slot >= record.region_count || record.mapped == nullptr)
        {
            return;
        }
        d3d12_buffer::region_gap& gap = record.gaps[slot];
        if (gap.empty())
        {
            return;
        }
        if (record.latest_region != slot)
        {
            const std::byte* source = record.mapped + record.region_offset(record.latest_region);
            std::byte* target = record.mapped + record.region_offset(slot);
            const size_t head_end = std::min(gap.end, skip_begin);
            if (head_end > gap.begin)
            {
                std::memcpy(target + gap.begin, source + gap.begin, head_end - gap.begin);
            }
            const size_t tail_begin = std::max(gap.begin, skip_end);
            if (gap.end > tail_begin)
            {
                std::memcpy(target + tail_begin, source + tail_begin, gap.end - tail_begin);
            }
        }
        gap = {};
    }

    void d3d12_device::ensure_host_region_current(d3d12_buffer& record)
    {
        if (record.region_count <= 1 || record.mapped == nullptr)
        {
            return;
        }
        const std::lock_guard lock{m_host_region_mutex};
        const uint32_t slot = m_frame.frame_slot();
        if (record.gaps[slot].empty())
        {
            return;
        }
        // Only a frame still executing that read this copy makes the copy
        // wait.
        if (region_in_flight(m_frame.slot_fence_value(slot), record.created_fence, m_frame.completed_fence_value()))
        {
            m_frame.wait_current_slot();
        }
        sync_host_region(record, slot, 0, 0);
    }

    bool d3d12_device::read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset)
    {
        const d3d12_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || record->mapped == nullptr || record->region_count != 1 || out == nullptr ||
            offset > record->size || size > record->size - offset)
        {
            return false;
        }
        std::memcpy(out, record->mapped + offset, size);
        return true;
    }

    upload_allocation d3d12_device::allocate_upload(size_t size)
    {
        if (m_upload_data == nullptr)
        {
            return {};
        }
        const std::lock_guard lock{m_upload_mutex};
        const std::optional<size_t> offset = m_upload_ring.allocate(size, m_limits.uniform_buffer_offset_alignment);
        if (!offset)
        {
            if (!m_upload_full_logged)
            {
                m_upload_full_logged = true;
                LOG_ERR("d3d12: allocate_upload: %zu bytes do not fit the %zu-byte upload ring (%zu in use)",
                        size,
                        m_upload_ring.capacity(),
                        m_upload_ring.used());
            }
            return {};
        }
        upload_allocation allocation{};
        allocation.buffer_handle = m_upload_buffer;
        allocation.offset = *offset;
        allocation.size = size;
        allocation.data = m_upload_data + *offset;
        return allocation;
    }

    buffer d3d12_device::upload_buffer() const noexcept
    {
        return m_upload_buffer;
    }

    void d3d12_device::set_debug_name(buffer handle, const char* name)
    {
        if (const d3d12_buffer* record = m_buffers.lookup(handle.id); record != nullptr && record->resource != nullptr)
        {
            record->resource->SetName(widen(name).c_str());
        }
    }

    d3d12_buffer* d3d12_device::lookup_buffer(buffer handle)
    {
        return m_buffers.lookup(handle.id);
    }

    bool d3d12_device::fill_buffer(ID3D12GraphicsCommandList* list,
                                   resource_state_tracker& states,
                                   uint64_t key,
                                   d3d12_buffer& record,
                                   size_t offset,
                                   size_t size,
                                   uint32_t value)
    {
        if (offset > record.size || size > record.size - offset || size % 4 != 0)
        {
            return false;
        }
        d3d12_transfer::staging source{};
        if (!m_transfer.stage(size, 4, source))
        {
            return false;
        }
        for (size_t at = 0; at < size; at += 4)
        {
            std::memcpy(source.data + at, &value, 4);
        }
        states.rest_all();
        states.use_buffer(key, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        record_transitions(list, states);
        list->CopyBufferRegion(
            record.resource, record.region_offset(m_frame.frame_slot()) + offset, source.resource, source.offset, size);
        return true;
    }

    buffer d3d12_device::copy_scratch(size_t size)
    {
        if (m_copy_scratch.valid() && size <= m_copy_scratch_size)
        {
            return m_copy_scratch;
        }
        if (m_copy_scratch.valid())
        {
            destroy(m_copy_scratch);
            m_copy_scratch = {};
            m_copy_scratch_size = 0;
        }
        // Room to grow, so a target resized a little at a time does not
        // replace it every frame.
        constexpr size_t smallest = size_t{64} << 10;
        size_t capacity = smallest;
        while (capacity < size)
        {
            capacity *= 2;
        }
        buffer_descriptor descriptor{};
        descriptor.size = capacity;
        descriptor.usage = buffer_usage_copy_src | buffer_usage_copy_dst;
        descriptor.hint = buffer_usage_hint::static_data;
        m_copy_scratch = create_buffer(descriptor);
        if (!m_copy_scratch.valid())
        {
            LOG_ERR("d3d12: no scratch of %zu bytes for a texture copy", capacity);
            return {};
        }
        m_copy_scratch_size = capacity;
        set_debug_name(m_copy_scratch, "texture copy scratch");
        return m_copy_scratch;
    }

    ID3D12CommandSignature* d3d12_device::draw_indexed_signature(uint32_t stride)
    {
        const std::lock_guard lock{m_record_mutex};
        if (stride < sizeof(D3D12_DRAW_INDEXED_ARGUMENTS))
        {
            stride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
        }
        com_ptr<ID3D12CommandSignature>& signature = m_draw_signatures[stride];
        if (!signature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC argument{};
            argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
            D3D12_COMMAND_SIGNATURE_DESC desc{};
            desc.ByteStride = stride;
            desc.NumArgumentDescs = 1;
            desc.pArgumentDescs = &argument;
            if (!check(m_device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature)),
                       "CreateCommandSignature"))
            {
                return nullptr;
            }
        }
        return signature.Get();
    }

    ID3D12CommandSignature* d3d12_device::dispatch_mesh_signature(uint32_t stride)
    {
        const std::lock_guard lock{m_record_mutex};
        stride = mesh_dispatch_stride(stride);
        com_ptr<ID3D12CommandSignature>& signature = m_mesh_signatures[stride];
        if (!signature)
        {
            D3D12_INDIRECT_ARGUMENT_DESC argument{};
            argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH;
            D3D12_COMMAND_SIGNATURE_DESC desc{};
            desc.ByteStride = stride;
            desc.NumArgumentDescs = 1;
            desc.pArgumentDescs = &argument;
            if (!check(m_device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature)),
                       "CreateCommandSignature"))
            {
                return nullptr;
            }
        }
        return signature.Get();
    }
} // namespace rendering_engine::gpu::backend::d3d12
