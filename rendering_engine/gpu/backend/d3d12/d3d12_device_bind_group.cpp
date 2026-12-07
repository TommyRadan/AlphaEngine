// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_bind_group.cpp
 * @brief @c d3d12_device's bind-group layouts and bind groups.
 *
 * A layout assigns each entry a place in its group's tables (the mapping
 * of the portable binding model, bind_group.hpp): a slot of the
 * CBV/SRV/UAV table for a static uniform buffer, a texture or a storage
 * texture, two for a storage buffer (its shader-resource view, then its
 * unordered-access view, since the layout does not say which the shader
 * declares), a slot of the sampler table for the sampler of a texture
 * entry, and a root CBV for a dynamic uniform buffer, whose address moves
 * with every bind. A bind group writes its tables once into the
 * shader-visible heaps; a group over a multi-buffered buffer has one
 * CBV/SRV/UAV table per frame slot. Sampler tables are shared by every
 * group that names the same samplers, which keeps their number within
 * the sampler heap's 2048. A structured view needs the element size the
 * shader declares, which only a pipeline's reflection tells, so a
 * storage buffer's views are written when the group is first bound with
 * a pipeline that reads it.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <stdexcept>

#include <core/log.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    static_assert(shader_bindings::sampler_offset == sampler_binding_offset,
                  "the shaders' BINDING_SAMPLER_OFFSET must match gpu::sampler_binding_offset");

    namespace
    {
        uint64_t hash_combine(uint64_t seed, uint64_t value)
        {
            return seed ^ (value + 0x9E3779B97F4A7C15ull + (seed << 6) + (seed >> 2));
        }

        size_t align_up(size_t value, size_t alignment)
        {
            return (value + alignment - 1) / alignment * alignment;
        }
    } // namespace

    bind_group_layout d3d12_device::create_bind_group_layout(const bind_group_layout_descriptor& descriptor)
    {
        d3d12_bind_group_layout record{};
        record.descriptor = descriptor;
        for (const bind_group_layout_entry& entry : descriptor.entries)
        {
            if (entry.binding >= max_binding_number)
            {
                LOG_ERR("d3d12: create_bind_group_layout: binding %u is not below %u, where the sampler bindings "
                        "start",
                        entry.binding,
                        max_binding_number);
                throw std::runtime_error{"bind group layout binding out of range"};
            }
        }
        d3d12_layout_tables tables = make_layout_tables(descriptor);
        record.slots = std::move(tables.slots);
        record.table_size = tables.table_size;
        record.sampler_table_size = tables.sampler_table_size;
        record.dynamic_count = tables.dynamic_count;
        return bind_group_layout{m_bind_group_layouts.insert(std::move(record))};
    }

    void d3d12_device::destroy(bind_group_layout handle)
    {
        m_bind_group_layouts.remove(handle.id);
    }

    void d3d12_device::write_group_tables(d3d12_bind_group& group, const d3d12_bind_group_layout& layout)
    {
        const auto entry_at = [&](uint32_t binding, binding_kind kind) -> const binding_value*
        {
            for (const binding_value& value : group.entries)
            {
                if (value.binding == binding && value.kind == kind)
                {
                    return &value;
                }
            }
            return nullptr;
        };
        const auto copy = [this](uint32_t index, D3D12_CPU_DESCRIPTOR_HANDLE source)
        { m_device->CopyDescriptorsSimple(1, m_view_heap.cpu(index), source, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); };

        for (uint32_t table = 0; table < group.table_count; ++table)
        {
            const uint32_t base = group.tables[table].index;
            for (const d3d12_layout_slot& slot : layout.slots)
            {
                if (slot.table_slot == UINT32_MAX)
                {
                    continue;
                }
                const uint32_t index = base + slot.table_slot;
                switch (slot.entry.kind)
                {
                case binding_kind::uniform_buffer:
                {
                    const binding_value* value = entry_at(slot.entry.binding, binding_kind::uniform_buffer);
                    const d3d12_buffer* buf = value != nullptr ? m_buffers.lookup(value->buffer_value.id) : nullptr;
                    if (buf == nullptr || buf->resource == nullptr)
                    {
                        copy(index, m_null_cbv);
                        break;
                    }
                    const size_t start = buf->region_offset(table) + value->offset;
                    const size_t size = value->size != 0 ? value->size : buf->size - std::min(value->offset, buf->size);
                    D3D12_CONSTANT_BUFFER_VIEW_DESC view{};
                    view.BufferLocation = buf->address + start;
                    view.SizeInBytes =
                        static_cast<UINT>(std::min(align_up(size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT),
                                                   buf->region_stride * buf->region_count - start));
                    m_device->CreateConstantBufferView(&view, m_view_heap.cpu(index));
                    break;
                }
                case binding_kind::storage_buffer:
                    break;
                case binding_kind::texture:
                {
                    const binding_value* value = entry_at(slot.entry.binding, binding_kind::texture);
                    const d3d12_texture* tex = value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                    if (tex == nullptr || tex->srv.ptr == 0)
                    {
                        tex = m_textures.lookup(default_texture(slot.entry.dimension).id);
                    }
                    copy(index, tex != nullptr ? tex->srv : m_null_srv);
                    break;
                }
                case binding_kind::storage_texture:
                {
                    const binding_value* value = entry_at(slot.entry.binding, binding_kind::storage_texture);
                    d3d12_texture* tex = value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                    if (tex == nullptr || !tex->storage || value->storage_level >= tex->mip_levels)
                    {
                        copy(index, m_null_uav);
                        break;
                    }
                    D3D12_CPU_DESCRIPTOR_HANDLE& view = tex->storage_views[value->storage_level];
                    if (view.ptr == 0)
                    {
                        // Every layer of the level: a cube's faces are the
                        // layers of a 2D array, which is how a compute
                        // stage writes them.
                        D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
                        desc.Format = tex->dxgi;
                        if (tex->dimension == texture_dimension::d3)
                        {
                            desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                            desc.Texture3D.MipSlice = value->storage_level;
                            desc.Texture3D.WSize = UINT_MAX;
                        }
                        else if (tex->array_layers > 1)
                        {
                            desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                            desc.Texture2DArray.MipSlice = value->storage_level;
                            desc.Texture2DArray.ArraySize = tex->array_layers;
                        }
                        else
                        {
                            desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                            desc.Texture2D.MipSlice = value->storage_level;
                        }
                        view = m_view_cpu_heap.allocate();
                        m_device->CreateUnorderedAccessView(tex->resource, nullptr, &desc, view);
                    }
                    copy(index, view);
                    break;
                }
                case binding_kind::acceleration_structure:
                {
                    const binding_value* value = entry_at(slot.entry.binding, binding_kind::acceleration_structure);
                    const D3D12_GPU_VIRTUAL_ADDRESS address =
                        value != nullptr ? acceleration_structure_address(value->acceleration_structure_value) : 0;
                    if (address == 0)
                    {
                        LOG_ERR("d3d12: bind group slot %u names no live acceleration structure", slot.entry.binding);
                        copy(index, m_null_srv);
                        break;
                    }
                    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
                    view.Format = DXGI_FORMAT_UNKNOWN;
                    view.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
                    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    view.RaytracingAccelerationStructure.Location = address;
                    // The view names the structure by address alone.
                    m_device->CreateShaderResourceView(nullptr, &view, m_view_heap.cpu(index));
                    break;
                }
                case binding_kind::sampler:
                    break;
                }
            }
        }
    }

    bind_group d3d12_device::create_bind_group(const bind_group_descriptor& descriptor)
    {
        const d3d12_bind_group_layout* layout = m_bind_group_layouts.lookup(descriptor.layout.id);
        if (layout == nullptr)
        {
            return {};
        }
        d3d12_bind_group record{};
        record.layout = descriptor.layout;
        record.entries = descriptor.entries;
        record.dynamic_count = layout->dynamic_count;
        record.table_count = 1;
        for (const binding_value& entry : descriptor.entries)
        {
            if (entry.kind != binding_kind::uniform_buffer && entry.kind != binding_kind::storage_buffer)
            {
                continue;
            }
            const d3d12_buffer* buf = m_buffers.lookup(entry.buffer_value.id);
            if (buf != nullptr && buf->region_count > 1)
            {
                record.table_count = buf->region_count;
                break;
            }
        }
        if (layout->table_size != 0)
        {
            for (uint32_t table = 0; table < record.table_count; ++table)
            {
                record.tables[table] = m_view_heap.allocate(layout->table_size);
                if (!record.tables[table].valid())
                {
                    LOG_ERR("d3d12: create_bind_group: the shader-visible descriptor heap is full");
                    release_bind_group_tables(record);
                    return {};
                }
            }
            write_group_tables(record, *layout);
        }
        else
        {
            record.table_count = 0;
        }

        if (layout->sampler_table_size != 0)
        {
            // The samplers in slot order: the standalone sampler named at a
            // texture's binding, else the texture's own.
            std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> samplers(layout->sampler_table_size,
                                                              D3D12_CPU_DESCRIPTOR_HANDLE{0});
            for (const d3d12_layout_slot& slot : layout->slots)
            {
                if (slot.sampler_slot == UINT32_MAX)
                {
                    continue;
                }
                D3D12_CPU_DESCRIPTOR_HANDLE chosen{0};
                for (const binding_value& value : descriptor.entries)
                {
                    if (value.binding == slot.entry.binding && value.kind == binding_kind::sampler)
                    {
                        if (const d3d12_sampler* standalone = m_samplers.lookup(value.sampler_value.id))
                        {
                            chosen = standalone->native;
                        }
                    }
                }
                if (chosen.ptr == 0)
                {
                    for (const binding_value& value : descriptor.entries)
                    {
                        if (value.binding == slot.entry.binding && value.kind == binding_kind::texture)
                        {
                            if (const d3d12_texture* tex = m_textures.lookup(value.texture_value.id))
                            {
                                chosen = tex->default_sampler;
                            }
                        }
                    }
                }
                if (chosen.ptr == 0)
                {
                    chosen = cached_sampler(sampler_descriptor{});
                }
                samplers[slot.sampler_slot] = chosen;
            }
            uint64_t key = layout->sampler_table_size;
            for (const D3D12_CPU_DESCRIPTOR_HANDLE handle : samplers)
            {
                key = hash_combine(key, handle.ptr);
            }
            shared_sampler_table& shared = m_sampler_tables[key];
            if (shared.users == 0)
            {
                shared.range = m_sampler_heap.allocate(layout->sampler_table_size);
                if (!shared.range.valid())
                {
                    LOG_ERR("d3d12: create_bind_group: the shader-visible sampler heap is full");
                    m_sampler_tables.erase(key);
                    release_bind_group_tables(record);
                    return {};
                }
                for (uint32_t i = 0; i < samplers.size(); ++i)
                {
                    m_device->CopyDescriptorsSimple(
                        1, m_sampler_heap.cpu(shared.range.index + i), samplers[i], D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                }
            }
            ++shared.users;
            record.sampler_table = shared.range;
            record.sampler_key = key;
        }
        return bind_group{m_bind_groups.insert(std::move(record))};
    }

    void d3d12_device::release_bind_group_tables(d3d12_bind_group& group)
    {
        for (uint32_t table = 0; table < max_frames_in_flight; ++table)
        {
            const d3d12_descriptor_range range = group.tables[table];
            if (range.valid())
            {
                m_frame.defer([this, range] { m_view_heap.free(range); });
            }
            group.tables[table] = {};
        }
        if (group.sampler_table.valid())
        {
            const auto found = m_sampler_tables.find(group.sampler_key);
            if (found != m_sampler_tables.end() && --found->second.users == 0)
            {
                const d3d12_descriptor_range range = found->second.range;
                m_sampler_tables.erase(found);
                m_frame.defer([this, range] { m_sampler_heap.free(range); });
            }
            group.sampler_table = {};
        }
    }

    void d3d12_device::destroy(bind_group handle)
    {
        d3d12_bind_group* record = m_bind_groups.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        release_bind_group_tables(*record);
        m_bind_groups.remove(handle.id);
    }

    d3d12_descriptor_range d3d12_device::prepare_bind_group(d3d12_bind_group& group)
    {
        const std::lock_guard lock{m_record_mutex};
        if (group.table_count > 1)
        {
            for (const binding_value& entry : group.entries)
            {
                if (entry.kind != binding_kind::uniform_buffer && entry.kind != binding_kind::storage_buffer)
                {
                    continue;
                }
                if (d3d12_buffer* buf = m_buffers.lookup(entry.buffer_value.id))
                {
                    ensure_host_region_current(*buf);
                }
            }
        }
        return group.table(m_frame.frame_slot());
    }

    D3D12_GPU_VIRTUAL_ADDRESS d3d12_device::bind_group_buffer_address(const d3d12_bind_group& group, uint32_t binding)
    {
        const std::lock_guard lock{m_record_mutex};
        for (const binding_value& value : group.entries)
        {
            if (value.binding != binding || value.kind != binding_kind::uniform_buffer)
            {
                continue;
            }
            d3d12_buffer* buf = m_buffers.lookup(value.buffer_value.id);
            if (buf == nullptr)
            {
                return 0;
            }
            ensure_host_region_current(*buf);
            return buf->address + buf->region_offset(m_frame.frame_slot()) + value.offset;
        }
        return 0;
    }

    D3D12_GPU_VIRTUAL_ADDRESS d3d12_device::bind_group_storage_address(const d3d12_bind_group& group, uint32_t binding)
    {
        const std::lock_guard lock{m_record_mutex};
        for (const binding_value& value : group.entries)
        {
            if (value.binding != binding || value.kind != binding_kind::storage_buffer)
            {
                continue;
            }
            d3d12_buffer* buf = m_buffers.lookup(value.buffer_value.id);
            if (buf == nullptr)
            {
                return 0;
            }
            ensure_host_region_current(*buf);
            return buf->address + buf->region_offset(m_frame.frame_slot()) + value.offset;
        }
        return 0;
    }

    d3d12_bind_group* d3d12_device::lookup_bind_group(bind_group handle)
    {
        return m_bind_groups.lookup(handle.id);
    }

    void d3d12_device::bind_descriptor_heaps(ID3D12GraphicsCommandList* list)
    {
        ID3D12DescriptorHeap* heaps[] = {m_view_heap.heap(), m_sampler_heap.heap()};
        list->SetDescriptorHeaps(2, heaps);
    }
} // namespace rendering_engine::gpu::backend::d3d12
