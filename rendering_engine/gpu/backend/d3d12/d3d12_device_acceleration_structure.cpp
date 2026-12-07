// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_acceleration_structure.cpp
 * @brief @c d3d12_device's acceleration structures (DXR 1.1, inline ray
 *        tracing): creation sized by the device's prebuild information, the
 *        builds, refits and compacting copies the command encoder records,
 *        and the compacted-size read-back.
 *
 * Every structure owns its storage (a buffer in the
 * RAYTRACING_ACCELERATION_STRUCTURE state for its whole life), its scratch
 * (created in COMMON, promoted to unordered access by each build and decayed
 * back after each submission, sized for the larger of a build and an update)
 * and, at the top level, an instance buffer in host-visible memory with one
 * region per frame slot. None of them enters the resource-state tracker, and
 * the only synchronisation they need is a UAV
 * barrier before and after each build or copy, which orders it against the
 * previous build that shared its scratch, the reads of the structure that
 * follow, and every unordered-access write before it.
 */

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <D3D12MemAlloc.h>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS build_flags(acceleration_structure_flags flags)
        {
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS out =
                (flags & acceleration_structure_prefer_fast_build) != 0u
                    ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD
                    : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
            if ((flags & acceleration_structure_allow_update) != 0u)
            {
                out |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
            }
            if ((flags & acceleration_structure_allow_compaction) != 0u)
            {
                out |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
            }
            return out;
        }

        const char* name_of(const acceleration_structure_descriptor& descriptor)
        {
            return descriptor.debug_name != nullptr ? descriptor.debug_name : "(unnamed)";
        }

        // Every unordered-access read and write before it ends before every
        // one after it begins: a build's scratch and storage are written as
        // unordered access, and a trace reads the structure as one.
        void uav_barrier(ID3D12GraphicsCommandList* list)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = nullptr;
            list->ResourceBarrier(1, &barrier);
        }

        // The DXR command list interface of @p list, or null where the
        // runtime has none.
        com_ptr<ID3D12GraphicsCommandList4> dxr_list(ID3D12GraphicsCommandList* list)
        {
            com_ptr<ID3D12GraphicsCommandList4> out;
            if (list == nullptr || FAILED(list->QueryInterface(IID_PPV_ARGS(&out))))
            {
                return {};
            }
            return out;
        }
    } // namespace

    bool d3d12_device::create_owned_buffer(d3d12_owned_buffer& out,
                                           uint64_t size,
                                           D3D12_HEAP_TYPE heap,
                                           D3D12_RESOURCE_STATES state,
                                           bool unordered_access,
                                           const wchar_t* name)
    {
        D3D12MA::ALLOCATION_DESC allocation_desc{};
        bool mapped = false;
        if (heap == D3D12_HEAP_TYPE_UPLOAD)
        {
            allocation_desc.CustomPool = m_host_pool;
            mapped = true;
        }
        else if (heap == D3D12_HEAP_TYPE_READBACK)
        {
            allocation_desc.CustomPool = m_readback_pool;
            mapped = true;
        }
        else
        {
            allocation_desc.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        }
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = unordered_access ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        d3d12_owned_buffer made{};
        if (!check(m_allocator->CreateResource(
                       &allocation_desc, &desc, state, nullptr, &made.allocation, IID_PPV_ARGS(&made.resource)),
                   "D3D12MA::Allocator::CreateResource (acceleration structure)"))
        {
            return false;
        }
        made.resource->SetName(name);
        made.address = made.resource->GetGPUVirtualAddress();
        made.size = size;
        if (mapped)
        {
            void* data = nullptr;
            const D3D12_RANGE nothing_read{0, 0};
            if (!check(made.resource->Map(0, &nothing_read, &data), "ID3D12Resource::Map (acceleration structure)"))
            {
                made.resource->Release();
                made.allocation->Release();
                return false;
            }
            made.mapped = static_cast<std::byte*>(data);
        }
        m_memory.buffer_bytes += size;
        out = made;
        return true;
    }

    bool d3d12_device::allocate_acceleration_structure(d3d12_acceleration_structure& record,
                                                       uint64_t storage_size,
                                                       uint64_t scratch_size)
    {
        const auto aligned = [](uint64_t bytes)
        { return align_acceleration_structure_size(bytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT); };
        bool ok = create_owned_buffer(record.storage,
                                      aligned(storage_size),
                                      D3D12_HEAP_TYPE_DEFAULT,
                                      D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                      true,
                                      L"acceleration structure");
        if (ok && scratch_size != 0)
        {
            ok = create_owned_buffer(record.scratch,
                                     aligned(scratch_size),
                                     D3D12_HEAP_TYPE_DEFAULT,
                                     D3D12_RESOURCE_STATE_COMMON,
                                     true,
                                     L"acceleration structure scratch");
        }
        if (ok && record.descriptor.level == acceleration_structure_level::top)
        {
            record.instance_region_stride = align_acceleration_structure_size(
                static_cast<uint64_t>(record.descriptor.max_instances) * sizeof(packed_acceleration_structure_instance),
                D3D12_RAYTRACING_INSTANCE_DESCS_BYTE_ALIGNMENT);
            ok = create_owned_buffer(record.instances,
                                     record.instance_region_stride * max_frames_in_flight,
                                     D3D12_HEAP_TYPE_UPLOAD,
                                     D3D12_RESOURCE_STATE_GENERIC_READ,
                                     false,
                                     L"acceleration structure instances");
        }
        if (ok && (record.descriptor.flags & acceleration_structure_allow_compaction) != 0u)
        {
            ok = create_owned_buffer(record.postbuild,
                                     sizeof(uint64_t),
                                     D3D12_HEAP_TYPE_DEFAULT,
                                     D3D12_RESOURCE_STATE_COMMON,
                                     true,
                                     L"acceleration structure post-build") &&
                 create_owned_buffer(record.postbuild_readback,
                                     sizeof(uint64_t),
                                     D3D12_HEAP_TYPE_READBACK,
                                     D3D12_RESOURCE_STATE_COPY_DEST,
                                     false,
                                     L"acceleration structure post-build read-back");
        }
        if (!ok)
        {
            release_acceleration_structure(record, true);
        }
        return ok;
    }

    void d3d12_device::release_acceleration_structure(d3d12_acceleration_structure& record, bool now)
    {
        std::vector<d3d12_owned_buffer> owned;
        for (d3d12_owned_buffer* buffer :
             {&record.storage, &record.scratch, &record.instances, &record.postbuild, &record.postbuild_readback})
        {
            if (buffer->resource != nullptr)
            {
                m_memory.buffer_bytes -= std::min(m_memory.buffer_bytes, buffer->size);
                owned.push_back(*buffer);
            }
            *buffer = {};
        }
        auto release = [owned]
        {
            for (const d3d12_owned_buffer& buffer : owned)
            {
                buffer.resource->Release();
                if (buffer.allocation != nullptr)
                {
                    buffer.allocation->Release();
                }
            }
        };
        if (now)
        {
            release();
        }
        else
        {
            // A submission in flight may still trace through it or build it.
            m_frame.defer(std::move(release));
        }
    }

    acceleration_structure
    d3d12_device::create_acceleration_structure(const acceleration_structure_descriptor& descriptor)
    {
        if (!m_features.ray_query || !m_device5)
        {
            return device::create_acceleration_structure(descriptor);
        }
        if (const std::string problem = validate(descriptor); !problem.empty())
        {
            LOG_ERR("create_acceleration_structure %s: %s", name_of(descriptor), problem.c_str());
            return {};
        }

        // The sizes come from the shape alone: the counts and formats, not
        // the addresses, which a build fills in.
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometries;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
        inputs.Flags = build_flags(descriptor.flags);
        inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        if (descriptor.level == acceleration_structure_level::bottom)
        {
            for (const acceleration_structure_geometry& geometry : descriptor.geometries)
            {
                const d3d12_buffer* vertices = m_buffers.lookup(geometry.vertex_buffer.id);
                const d3d12_buffer* indices =
                    geometry.index_buffer.valid() ? m_buffers.lookup(geometry.index_buffer.id) : nullptr;
                if (vertices == nullptr || (geometry.index_buffer.valid() && indices == nullptr))
                {
                    LOG_ERR("create_acceleration_structure %s: a geometry names a buffer that does not exist",
                            name_of(descriptor));
                    return {};
                }
                D3D12_RAYTRACING_GEOMETRY_DESC g{};
                g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                g.Flags = geometry.opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
                g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                g.Triangles.VertexCount = geometry.vertex_count;
                g.Triangles.VertexBuffer.StrideInBytes = geometry.vertex_stride;
                if (indices != nullptr)
                {
                    g.Triangles.IndexFormat =
                        geometry.index_type == index_format::uint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
                    g.Triangles.IndexCount = geometry.index_count;
                }
                geometries.push_back(g);
            }
            inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            inputs.NumDescs = static_cast<UINT>(geometries.size());
            inputs.pGeometryDescs = geometries.data();
        }
        else
        {
            inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
            inputs.NumDescs = descriptor.max_instances;
        }
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
        m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
        uint64_t scratch = sizes.ScratchDataSizeInBytes;
        if ((descriptor.flags & acceleration_structure_allow_update) != 0u)
        {
            scratch = std::max<uint64_t>(scratch, sizes.UpdateScratchDataSizeInBytes);
        }

        d3d12_acceleration_structure record{};
        record.descriptor = descriptor;
        // The name is the caller's; it need not outlive this call.
        record.descriptor.debug_name = nullptr;
        if (!allocate_acceleration_structure(record, sizes.ResultDataMaxSizeInBytes, scratch))
        {
            LOG_ERR("create_acceleration_structure %s: allocation failed", name_of(descriptor));
            return {};
        }
        if (descriptor.debug_name != nullptr)
        {
            record.storage.resource->SetName(widen(descriptor.debug_name).c_str());
        }
        return acceleration_structure{m_acceleration_structures.insert(std::move(record))};
    }

    void d3d12_device::destroy(acceleration_structure handle)
    {
        d3d12_acceleration_structure* record = m_acceleration_structures.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        release_acceleration_structure(*record, false);
        m_acceleration_structures.remove(handle.id);
    }

    void d3d12_device::destroy_acceleration_structures()
    {
        m_acceleration_structures.for_each([&](d3d12_acceleration_structure& record)
                                           { release_acceleration_structure(record, true); });
        m_acceleration_structures.clear();
    }

    D3D12_GPU_VIRTUAL_ADDRESS d3d12_device::acceleration_structure_address(acceleration_structure handle)
    {
        const d3d12_acceleration_structure* record = m_acceleration_structures.lookup(handle.id);
        return record != nullptr ? record->storage.address : 0;
    }

    uint64_t d3d12_device::acceleration_structure_compacted_size(acceleration_structure source)
    {
        d3d12_acceleration_structure* record = m_acceleration_structures.lookup(source.id);
        if (record == nullptr || record->postbuild_readback.mapped == nullptr || record->postbuild_fence == 0)
        {
            return 0;
        }
        if (record->compacted_size == 0 && m_frame.completed_fence_value() >= record->postbuild_fence)
        {
            std::memcpy(&record->compacted_size, record->postbuild_readback.mapped, sizeof(uint64_t));
        }
        return record->compacted_size;
    }

    acceleration_structure d3d12_device::create_compacted_acceleration_structure(acceleration_structure source)
    {
        const uint64_t size = acceleration_structure_compacted_size(source);
        const d3d12_acceleration_structure* original = m_acceleration_structures.lookup(source.id);
        if (original == nullptr || size == 0)
        {
            LOG_ERR("create_compacted_acceleration_structure: the source's compacted size is not known yet");
            return {};
        }
        d3d12_acceleration_structure record{};
        record.descriptor = original->descriptor;
        // The copy is compacted already; it reports no size of its own.
        record.descriptor.flags &= ~acceleration_structure_allow_compaction;
        const uint64_t scratch =
            (record.descriptor.flags & acceleration_structure_allow_update) != 0u ? original->scratch.size : 0;
        if (!allocate_acceleration_structure(record, size, scratch))
        {
            LOG_ERR("create_compacted_acceleration_structure: allocation failed");
            return {};
        }
        return acceleration_structure{m_acceleration_structures.insert(std::move(record))};
    }

    void d3d12_device::record_compacted_size(ID3D12GraphicsCommandList4* list, d3d12_acceleration_structure& record)
    {
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC info{};
        info.DestBuffer = record.postbuild.address;
        info.InfoType = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
        const D3D12_GPU_VIRTUAL_ADDRESS source = record.storage.address;
        list->EmitRaytracingAccelerationStructurePostbuildInfo(&info, 1, &source);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = record.postbuild.resource;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &barrier);
        list->CopyBufferRegion(record.postbuild_readback.resource, 0, record.postbuild.resource, 0, sizeof(uint64_t));
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        // Read once the frame this list is submitted in has completed.
        record.postbuild_fence = m_frame.next_fence_value();
        record.compacted_size = 0;
    }

    void d3d12_device::record_bottom_level_build(ID3D12GraphicsCommandList* list,
                                                 resource_state_tracker& states,
                                                 acceleration_structure target,
                                                 acceleration_structure_build_mode mode)
    {
        d3d12_acceleration_structure* record = m_acceleration_structures.lookup(target.id);
        const com_ptr<ID3D12GraphicsCommandList4> dxr = dxr_list(list);
        if (record == nullptr || record->storage.resource == nullptr ||
            record->descriptor.level != acceleration_structure_level::bottom || !dxr)
        {
            LOG_ERR("build_bottom_level: not a live bottom-level acceleration structure");
            return;
        }
        const bool update = mode == acceleration_structure_build_mode::update;
        if (update)
        {
            if (const std::string problem = validate_update(record->descriptor); !problem.empty())
            {
                LOG_ERR("build_bottom_level: %s", problem.c_str());
                return;
            }
            if (!record->built)
            {
                LOG_ERR("build_bottom_level: a structure is built before it is refit");
                return;
            }
        }

        const uint32_t slot = frame_slot();
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometries;
        geometries.reserve(record->descriptor.geometries.size());
        for (const acceleration_structure_geometry& geometry : record->descriptor.geometries)
        {
            d3d12_buffer* vertices = m_buffers.lookup(geometry.vertex_buffer.id);
            d3d12_buffer* indices =
                geometry.index_buffer.valid() ? m_buffers.lookup(geometry.index_buffer.id) : nullptr;
            if (vertices == nullptr || (geometry.index_buffer.valid() && indices == nullptr))
            {
                LOG_ERR("build_bottom_level: a geometry's buffer was destroyed");
                return;
            }
            // The build reads its inputs as a non-pixel shader resource.
            ensure_buffer_current(*vertices);
            states.use_buffer(
                geometry.vertex_buffer.id, buffer_read_states, buffer_read_states, resource_state::shader_read);
            D3D12_RAYTRACING_GEOMETRY_DESC g{};
            g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            g.Flags = geometry.opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
            g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            g.Triangles.VertexCount = geometry.vertex_count;
            g.Triangles.VertexBuffer.StartAddress =
                vertices->address + vertices->region_offset(slot) + geometry.vertex_offset;
            g.Triangles.VertexBuffer.StrideInBytes = geometry.vertex_stride;
            if (indices != nullptr)
            {
                ensure_buffer_current(*indices);
                states.use_buffer(
                    geometry.index_buffer.id, buffer_read_states, buffer_read_states, resource_state::shader_read);
                g.Triangles.IndexFormat =
                    geometry.index_type == index_format::uint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
                g.Triangles.IndexCount = geometry.index_count;
                g.Triangles.IndexBuffer = indices->address + indices->region_offset(slot) + geometry.index_offset;
            }
            geometries.push_back(g);
        }
        record_transitions(list, states);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
        build.DestAccelerationStructureData = record->storage.address;
        build.ScratchAccelerationStructureData = record->scratch.address;
        build.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        build.Inputs.Flags = build_flags(record->descriptor.flags);
        if (update)
        {
            build.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
            build.SourceAccelerationStructureData = record->storage.address;
        }
        build.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        build.Inputs.NumDescs = static_cast<UINT>(geometries.size());
        build.Inputs.pGeometryDescs = geometries.data();

        uav_barrier(list);
        dxr->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        uav_barrier(list);
        record->built = true;
        if (record->postbuild.resource != nullptr && !update)
        {
            record_compacted_size(dxr.Get(), *record);
        }
    }

    void d3d12_device::record_top_level_build(ID3D12GraphicsCommandList* list,
                                              acceleration_structure target,
                                              std::span<const acceleration_structure_instance> instances,
                                              acceleration_structure_build_mode mode)
    {
        d3d12_acceleration_structure* record = m_acceleration_structures.lookup(target.id);
        const com_ptr<ID3D12GraphicsCommandList4> dxr = dxr_list(list);
        if (record == nullptr || record->instances.mapped == nullptr || !dxr)
        {
            LOG_ERR("build_top_level: not a live top-level acceleration structure");
            return;
        }
        if (const std::string problem = validate_instances(record->descriptor, instances.size()); !problem.empty())
        {
            LOG_ERR("build_top_level: %s", problem.c_str());
            return;
        }
        const bool update = mode == acceleration_structure_build_mode::update;
        if (update)
        {
            if (const std::string problem = validate_update(record->descriptor); !problem.empty())
            {
                LOG_ERR("build_top_level: %s", problem.c_str());
                return;
            }
            if (!record->built || record->built_instances != instances.size())
            {
                LOG_ERR("build_top_level: a refit keeps the instance count of the build it refits");
                return;
            }
        }

        // This frame slot's region: a frame in flight reads its own.
        const uint64_t region = record->instance_region_stride * frame_slot();
        auto* packed = reinterpret_cast<packed_acceleration_structure_instance*>(record->instances.mapped + region);
        bool reported = false;
        for (size_t i = 0; i < instances.size(); ++i)
        {
            const d3d12_acceleration_structure* bottom = m_acceleration_structures.lookup(instances[i].bottom_level.id);
            uint64_t address = 0;
            if (bottom != nullptr && bottom->descriptor.level == acceleration_structure_level::bottom && bottom->built)
            {
                address = bottom->storage.address;
            }
            else if (!reported)
            {
                // An instance of address 0 is inactive: no ray hits it.
                LOG_WRN("build_top_level: instance %zu names no built bottom-level structure; it is left out", i);
                reported = true;
            }
            packed[i] = pack_instance(instances[i], address);
        }

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
        build.DestAccelerationStructureData = record->storage.address;
        build.ScratchAccelerationStructureData = record->scratch.address;
        build.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        build.Inputs.Flags = build_flags(record->descriptor.flags);
        if (update)
        {
            build.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
            build.SourceAccelerationStructureData = record->storage.address;
        }
        build.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        build.Inputs.NumDescs = static_cast<UINT>(instances.size());
        build.Inputs.InstanceDescs = record->instances.address + region;

        uav_barrier(list);
        dxr->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        uav_barrier(list);
        record->built = true;
        record->built_instances = static_cast<uint32_t>(instances.size());
        if (record->postbuild.resource != nullptr && !update)
        {
            record_compacted_size(dxr.Get(), *record);
        }
    }

    void d3d12_device::record_acceleration_structure_compaction(ID3D12GraphicsCommandList* list,
                                                                acceleration_structure target,
                                                                acceleration_structure source)
    {
        d3d12_acceleration_structure* destination = m_acceleration_structures.lookup(target.id);
        const d3d12_acceleration_structure* origin = m_acceleration_structures.lookup(source.id);
        const com_ptr<ID3D12GraphicsCommandList4> dxr = dxr_list(list);
        if (destination == nullptr || origin == nullptr || !origin->built || !dxr ||
            destination->descriptor.level != origin->descriptor.level)
        {
            LOG_ERR("compact_acceleration_structure: needs a built source and a compacted target of its level");
            return;
        }
        uav_barrier(list);
        dxr->CopyRaytracingAccelerationStructure(destination->storage.address,
                                                 origin->storage.address,
                                                 D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
        uav_barrier(list);
        destination->built = true;
        destination->built_instances = origin->built_instances;
    }
} // namespace rendering_engine::gpu::backend::d3d12
