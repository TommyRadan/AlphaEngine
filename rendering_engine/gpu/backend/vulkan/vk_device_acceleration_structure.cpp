// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device_acceleration_structure.cpp
 * @brief @c vk_device's acceleration structures (VK_KHR_acceleration_structure):
 *        creation sized by vkGetAccelerationStructureBuildSizesKHR, the
 *        builds, refits and compacting copies the command encoder records,
 *        and the compacted-size read-back.
 *
 * Every structure owns its storage, its scratch (sized for the larger of a
 * build and an update, so a refit never reallocates) and, at the top
 * level, a host-visible instance buffer with one region per frame slot.
 * A build is recorded between two global memory barriers: one makes every
 * earlier write in the command buffer (a compute pass deforming vertices,
 * a copy) visible to the build, the other makes the built structure
 * visible to every later read (a ray query in a compute or pixel shader, a
 * top-level build over it, a compacting copy) and holds every later write
 * to the build's inputs until the build has read them. Those are the only
 * barriers the backend records outside the resource-state tracker, which
 * tracks textures and buffers, not structures.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_allocator.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_check.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    namespace
    {
        VkBuildAccelerationStructureFlagsKHR build_flags(acceleration_structure_flags flags)
        {
            VkBuildAccelerationStructureFlagsKHR out = (flags & acceleration_structure_prefer_fast_build) != 0u
                                                           ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                                                           : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            if ((flags & acceleration_structure_allow_update) != 0u)
            {
                out |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
            }
            if ((flags & acceleration_structure_allow_compaction) != 0u)
            {
                out |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
            }
            return out;
        }

        VkAccelerationStructureTypeKHR structure_type(acceleration_structure_level level)
        {
            return level == acceleration_structure_level::top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                                                              : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        }

        const char* name_of(const acceleration_structure_descriptor& descriptor)
        {
            return descriptor.debug_name != nullptr ? descriptor.debug_name : "(unnamed)";
        }

        void memory_barrier(PFN_vkCmdPipelineBarrier2 barrier,
                            VkCommandBuffer cmd,
                            VkPipelineStageFlags2 src_stage,
                            VkAccessFlags2 src_access,
                            VkPipelineStageFlags2 dst_stage,
                            VkAccessFlags2 dst_access)
        {
            VkMemoryBarrier2 memory{};
            memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
            memory.srcStageMask = src_stage;
            memory.srcAccessMask = src_access;
            memory.dstStageMask = dst_stage;
            memory.dstAccessMask = dst_access;
            VkDependencyInfo dependency{};
            dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dependency.memoryBarrierCount = 1;
            dependency.pMemoryBarriers = &memory;
            barrier(cmd, &dependency);
        }

        // Every earlier write in the command buffer before the build or
        // copy reads its inputs (and before it overwrites its storage).
        void barrier_before_build(PFN_vkCmdPipelineBarrier2 barrier, VkCommandBuffer cmd)
        {
            memory_barrier(barrier,
                           cmd,
                           VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           VK_ACCESS_2_MEMORY_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                               VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
        }

        // The built structure before every later read of it, and the
        // build's reads of its inputs before every later write to them.
        void barrier_after_build(PFN_vkCmdPipelineBarrier2 barrier, VkCommandBuffer cmd)
        {
            memory_barrier(barrier,
                           cmd,
                           VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                           VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
        }
    } // namespace

    bool
    vk_device::create_owned_buffer(vk_owned_buffer& out, VkDeviceSize size, VkBufferUsageFlags usage, bool host_visible)
    {
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        const VmaAllocationCreateInfo alloc = host_visible ? host_mapped_allocation(false) : device_local_allocation();
        VmaAllocationInfo alloc_info{};
        vk_owned_buffer made{};
        if (!vk_check(vmaCreateBuffer(m_device.allocator(), &info, &alloc, &made.object, &made.allocation, &alloc_info),
                      "vmaCreateBuffer (acceleration structure)"))
        {
            return false;
        }
        made.size = size;
        made.mapped = host_visible ? alloc_info.pMappedData : nullptr;
        if (host_visible && made.mapped == nullptr)
        {
            vmaDestroyBuffer(m_device.allocator(), made.object, made.allocation);
            return false;
        }
        VkBufferDeviceAddressInfo address{};
        address.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        address.buffer = made.object;
        made.address = m_device.ray_query_functions().get_buffer_address(m_device.handle(), &address);
        m_memory.buffer_bytes += size;
        out = made;
        return true;
    }

    bool vk_device::allocate_acceleration_structure(vk_acceleration_structure& record,
                                                    VkDeviceSize storage_size,
                                                    VkDeviceSize scratch_size)
    {
        const vk_ray_query_functions& rt = m_device.ray_query_functions();
        bool ok = create_owned_buffer(
            record.storage, storage_size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false);
        if (ok && scratch_size != 0)
        {
            // Room to align the scratch address up to what the device asks.
            ok = create_owned_buffer(record.scratch,
                                     scratch_size + m_device.scratch_offset_alignment(),
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                     false);
        }
        if (ok && record.descriptor.level == acceleration_structure_level::top)
        {
            record.instance_region_stride = align_acceleration_structure_size(
                static_cast<uint64_t>(record.descriptor.max_instances) * sizeof(packed_acceleration_structure_instance),
                acceleration_structure_instance_alignment);
            ok = create_owned_buffer(record.instances,
                                     record.instance_region_stride * k_max_frames_in_flight,
                                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                                     true);
        }
        if (ok)
        {
            VkAccelerationStructureCreateInfoKHR info{};
            info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
            info.buffer = record.storage.object;
            info.size = storage_size;
            info.type = structure_type(record.descriptor.level);
            ok = vk_check(rt.create_acceleration_structure(m_device.handle(), &info, nullptr, &record.object),
                          "vkCreateAccelerationStructureKHR");
        }
        if (ok && (record.descriptor.flags & acceleration_structure_allow_compaction) != 0u)
        {
            VkQueryPoolCreateInfo query{};
            query.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            query.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
            query.queryCount = 1;
            ok = vk_check(vkCreateQueryPool(m_device.handle(), &query, nullptr, &record.compaction_query),
                          "vkCreateQueryPool (compacted size)");
        }
        if (!ok)
        {
            release_acceleration_structure(record, true);
            return false;
        }
        VkAccelerationStructureDeviceAddressInfoKHR address{};
        address.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
        address.accelerationStructure = record.object;
        record.address = rt.get_acceleration_structure_address(m_device.handle(), &address);
        return true;
    }

    void vk_device::release_acceleration_structure(vk_acceleration_structure& record, bool now)
    {
        const VkDevice dev = m_device.handle();
        const VmaAllocator allocator = m_device.allocator();
        const PFN_vkDestroyAccelerationStructureKHR destroy_structure =
            m_device.ray_query_functions().destroy_acceleration_structure;
        const VkAccelerationStructureKHR object = record.object;
        const VkQueryPool query = record.compaction_query;
        std::vector<vk_owned_buffer> buffers;
        for (vk_owned_buffer* owned : {&record.storage, &record.scratch, &record.instances})
        {
            if (owned->object != VK_NULL_HANDLE)
            {
                m_memory.buffer_bytes -= std::min(m_memory.buffer_bytes, static_cast<uint64_t>(owned->size));
                buffers.push_back(*owned);
            }
            *owned = {};
        }
        record.object = VK_NULL_HANDLE;
        record.compaction_query = VK_NULL_HANDLE;
        auto release = [dev, allocator, destroy_structure, object, query, buffers]
        {
            if (object != VK_NULL_HANDLE && destroy_structure != nullptr)
            {
                destroy_structure(dev, object, nullptr);
            }
            if (query != VK_NULL_HANDLE)
            {
                vkDestroyQueryPool(dev, query, nullptr);
            }
            for (const vk_owned_buffer& owned : buffers)
            {
                vmaDestroyBuffer(allocator, owned.object, owned.allocation);
            }
        };
        if (now)
        {
            release();
        }
        else
        {
            // A submission in flight may still trace through it or build it.
            enqueue_destroy(std::move(release));
        }
    }

    acceleration_structure vk_device::create_acceleration_structure(const acceleration_structure_descriptor& descriptor)
    {
        if (!m_features.ray_query)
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
        std::vector<VkAccelerationStructureGeometryKHR> geometries;
        std::vector<uint32_t> primitive_counts;
        if (descriptor.level == acceleration_structure_level::bottom)
        {
            for (const acceleration_structure_geometry& geometry : descriptor.geometries)
            {
                const vk_buffer* vertices = m_buffers.lookup(geometry.vertex_buffer.id);
                const vk_buffer* indices =
                    geometry.index_buffer.valid() ? m_buffers.lookup(geometry.index_buffer.id) : nullptr;
                if (vertices == nullptr || (geometry.index_buffer.valid() && indices == nullptr))
                {
                    LOG_ERR("create_acceleration_structure %s: a geometry names a buffer that does not exist",
                            name_of(descriptor));
                    return {};
                }
                if ((vertices->usage & buffer_usage_acceleration_structure_input) == 0u ||
                    (indices != nullptr && (indices->usage & buffer_usage_acceleration_structure_input) == 0u))
                {
                    LOG_ERR("create_acceleration_structure %s: a geometry's buffers were created without "
                            "buffer_usage_acceleration_structure_input",
                            name_of(descriptor));
                    return {};
                }
                VkAccelerationStructureGeometryKHR g{};
                g.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
                g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
                g.flags = geometry.opaque ? static_cast<VkGeometryFlagsKHR>(VK_GEOMETRY_OPAQUE_BIT_KHR) : 0u;
                g.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
                g.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
                g.geometry.triangles.vertexStride = geometry.vertex_stride;
                g.geometry.triangles.maxVertex = geometry.vertex_count - 1;
                g.geometry.triangles.indexType = !geometry.index_buffer.valid()                ? VK_INDEX_TYPE_NONE_KHR
                                                 : geometry.index_type == index_format::uint16 ? VK_INDEX_TYPE_UINT16
                                                                                               : VK_INDEX_TYPE_UINT32;
                geometries.push_back(g);
                primitive_counts.push_back(triangle_count(geometry));
            }
        }
        else
        {
            VkAccelerationStructureGeometryKHR g{};
            g.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
            g.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
            g.geometry.instances.arrayOfPointers = VK_FALSE;
            geometries.push_back(g);
            primitive_counts.push_back(descriptor.max_instances);
        }

        VkAccelerationStructureBuildGeometryInfoKHR build{};
        build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        build.type = structure_type(descriptor.level);
        build.flags = build_flags(descriptor.flags);
        build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.geometryCount = static_cast<uint32_t>(geometries.size());
        build.pGeometries = geometries.data();
        VkAccelerationStructureBuildSizesInfoKHR sizes{};
        sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        m_device.ray_query_functions().get_build_sizes(m_device.handle(),
                                                       VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                                       &build,
                                                       primitive_counts.data(),
                                                       &sizes);
        VkDeviceSize scratch = sizes.buildScratchSize;
        if ((descriptor.flags & acceleration_structure_allow_update) != 0u)
        {
            scratch = std::max(scratch, sizes.updateScratchSize);
        }

        vk_acceleration_structure record{};
        record.descriptor = descriptor;
        // The name is the caller's; it need not outlive this call.
        record.descriptor.debug_name = nullptr;
        if (!allocate_acceleration_structure(record, sizes.accelerationStructureSize, scratch))
        {
            LOG_ERR("create_acceleration_structure %s: allocation failed", name_of(descriptor));
            return {};
        }
        if (descriptor.debug_name != nullptr)
        {
            m_instance.name_object(m_device.handle(),
                                   VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR,
                                   reinterpret_cast<uint64_t>(record.object),
                                   descriptor.debug_name);
        }
        acceleration_structure handle{};
        handle.id = m_acceleration_structures.insert(std::move(record));
        return handle;
    }

    void vk_device::destroy(acceleration_structure handle)
    {
        vk_acceleration_structure* record = m_acceleration_structures.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        release_acceleration_structure(*record, false);
        m_acceleration_structures.remove(handle.id);
    }

    void vk_device::destroy_acceleration_structures()
    {
        m_acceleration_structures.for_each([&](vk_acceleration_structure& record)
                                           { release_acceleration_structure(record, true); });
        m_acceleration_structures.clear();
    }

    uint64_t vk_device::acceleration_structure_compacted_size(acceleration_structure source)
    {
        vk_acceleration_structure* record = m_acceleration_structures.lookup(source.id);
        if (record == nullptr || record->compaction_query == VK_NULL_HANDLE || !record->compaction_written)
        {
            return 0;
        }
        if (record->compacted_size == 0 && !m_device.device_lost())
        {
            // No wait: until the build's submission completes the query
            // is not ready and the size stays 0.
            uint64_t size = 0;
            const VkResult result = vkGetQueryPoolResults(m_device.handle(),
                                                          record->compaction_query,
                                                          0,
                                                          1,
                                                          sizeof(size),
                                                          &size,
                                                          sizeof(size),
                                                          VK_QUERY_RESULT_64_BIT);
            if (result == VK_SUCCESS)
            {
                record->compacted_size = size;
            }
            else if (result != VK_NOT_READY)
            {
                m_device.check_queue_result(result, "vkGetQueryPoolResults (compacted size)");
            }
        }
        return record->compacted_size;
    }

    acceleration_structure vk_device::create_compacted_acceleration_structure(acceleration_structure source)
    {
        const uint64_t size = acceleration_structure_compacted_size(source);
        const vk_acceleration_structure* original = m_acceleration_structures.lookup(source.id);
        if (original == nullptr || size == 0)
        {
            LOG_ERR("create_compacted_acceleration_structure: the source's compacted size is not known yet");
            return {};
        }
        vk_acceleration_structure record{};
        record.descriptor = original->descriptor;
        // The copy is compacted already; it reports no size of its own.
        record.descriptor.flags &= ~acceleration_structure_allow_compaction;
        // A refit of the copy needs as much scratch as one of the source.
        const VkDeviceSize scratch = (record.descriptor.flags & acceleration_structure_allow_update) != 0u
                                         ? original->scratch.size - m_device.scratch_offset_alignment()
                                         : 0;
        if (!allocate_acceleration_structure(record, size, scratch))
        {
            LOG_ERR("create_compacted_acceleration_structure: allocation failed");
            return {};
        }
        acceleration_structure handle{};
        handle.id = m_acceleration_structures.insert(std::move(record));
        return handle;
    }

    void vk_device::record_bottom_level_build(VkCommandBuffer cmd,
                                              acceleration_structure target,
                                              acceleration_structure_build_mode mode)
    {
        vk_acceleration_structure* record = m_acceleration_structures.lookup(target.id);
        if (record == nullptr || record->object == VK_NULL_HANDLE ||
            record->descriptor.level != acceleration_structure_level::bottom)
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

        std::vector<VkAccelerationStructureGeometryKHR> geometries;
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
        geometries.reserve(record->descriptor.geometries.size());
        ranges.reserve(record->descriptor.geometries.size());
        for (const acceleration_structure_geometry& geometry : record->descriptor.geometries)
        {
            vk_buffer* vertices = m_buffers.lookup(geometry.vertex_buffer.id);
            vk_buffer* indices = geometry.index_buffer.valid() ? m_buffers.lookup(geometry.index_buffer.id) : nullptr;
            if (vertices == nullptr || vertices->object == VK_NULL_HANDLE ||
                (geometry.index_buffer.valid() && (indices == nullptr || indices->object == VK_NULL_HANDLE)))
            {
                LOG_ERR("build_bottom_level: a geometry's buffer was destroyed");
                return;
            }
            const auto address_of = [&](vk_buffer& buf, size_t offset)
            {
                ensure_host_region_current(buf);
                VkBufferDeviceAddressInfo info{};
                info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
                info.buffer = buf.object;
                return m_device.ray_query_functions().get_buffer_address(m_device.handle(), &info) +
                       host_region_offset(buf) + offset;
            };
            VkAccelerationStructureGeometryKHR g{};
            g.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            g.flags = geometry.opaque ? static_cast<VkGeometryFlagsKHR>(VK_GEOMETRY_OPAQUE_BIT_KHR) : 0u;
            VkAccelerationStructureGeometryTrianglesDataKHR& triangles = g.geometry.triangles;
            triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            triangles.vertexData.deviceAddress = address_of(*vertices, geometry.vertex_offset);
            triangles.vertexStride = geometry.vertex_stride;
            triangles.maxVertex = geometry.vertex_count - 1;
            triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
            if (indices != nullptr)
            {
                triangles.indexType =
                    geometry.index_type == index_format::uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                triangles.indexData.deviceAddress = address_of(*indices, geometry.index_offset);
            }
            geometries.push_back(g);
            VkAccelerationStructureBuildRangeInfoKHR range{};
            range.primitiveCount = triangle_count(geometry);
            ranges.push_back(range);
        }

        VkAccelerationStructureBuildGeometryInfoKHR build{};
        build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        build.flags = build_flags(record->descriptor.flags);
        build.mode =
            update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.srcAccelerationStructure = update ? record->object : VK_NULL_HANDLE;
        build.dstAccelerationStructure = record->object;
        build.geometryCount = static_cast<uint32_t>(geometries.size());
        build.pGeometries = geometries.data();
        build.scratchData.deviceAddress =
            align_acceleration_structure_size(record->scratch.address, m_device.scratch_offset_alignment());

        const PFN_vkCmdPipelineBarrier2 barrier = m_device.cmd_pipeline_barrier2();
        barrier_before_build(barrier, cmd);
        const VkAccelerationStructureBuildRangeInfoKHR* range_list = ranges.data();
        m_device.ray_query_functions().cmd_build(cmd, 1, &build, &range_list);
        barrier_after_build(barrier, cmd);
        record->built = true;
        if (record->compaction_query != VK_NULL_HANDLE && !update)
        {
            vkCmdResetQueryPool(cmd, record->compaction_query, 0, 1);
            m_device.ray_query_functions().cmd_write_properties(cmd,
                                                                1,
                                                                &record->object,
                                                                VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                                                record->compaction_query,
                                                                0);
            record->compaction_written = true;
            record->compacted_size = 0;
        }
    }

    void vk_device::record_top_level_build(VkCommandBuffer cmd,
                                           acceleration_structure target,
                                           std::span<const acceleration_structure_instance> instances,
                                           acceleration_structure_build_mode mode)
    {
        vk_acceleration_structure* record = m_acceleration_structures.lookup(target.id);
        if (record == nullptr || record->object == VK_NULL_HANDLE || record->instances.mapped == nullptr)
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
        const VkDeviceSize region = record->instance_region_stride * frame_slot();
        auto* packed = reinterpret_cast<packed_acceleration_structure_instance*>(
            static_cast<std::byte*>(record->instances.mapped) + region);
        bool reported = false;
        for (size_t i = 0; i < instances.size(); ++i)
        {
            const vk_acceleration_structure* bottom = m_acceleration_structures.lookup(instances[i].bottom_level.id);
            uint64_t address = 0;
            if (bottom != nullptr && bottom->descriptor.level == acceleration_structure_level::bottom && bottom->built)
            {
                address = bottom->address;
            }
            else if (!reported)
            {
                // An instance of address 0 is inactive: it is skipped by
                // every ray.
                LOG_WRN("build_top_level: instance %zu names no built bottom-level structure; it is left out", i);
                reported = true;
            }
            packed[i] = pack_instance(instances[i], address);
        }

        VkAccelerationStructureGeometryKHR geometry{};
        geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        geometry.geometry.instances.arrayOfPointers = VK_FALSE;
        geometry.geometry.instances.data.deviceAddress = record->instances.address + region;

        VkAccelerationStructureBuildGeometryInfoKHR build{};
        build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        build.flags = build_flags(record->descriptor.flags);
        build.mode =
            update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.srcAccelerationStructure = update ? record->object : VK_NULL_HANDLE;
        build.dstAccelerationStructure = record->object;
        build.geometryCount = 1;
        build.pGeometries = &geometry;
        build.scratchData.deviceAddress =
            align_acceleration_structure_size(record->scratch.address, m_device.scratch_offset_alignment());
        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = static_cast<uint32_t>(instances.size());
        const VkAccelerationStructureBuildRangeInfoKHR* range_list = &range;

        const PFN_vkCmdPipelineBarrier2 barrier = m_device.cmd_pipeline_barrier2();
        barrier_before_build(barrier, cmd);
        m_device.ray_query_functions().cmd_build(cmd, 1, &build, &range_list);
        barrier_after_build(barrier, cmd);
        record->built = true;
        record->built_instances = static_cast<uint32_t>(instances.size());
        if (record->compaction_query != VK_NULL_HANDLE && !update)
        {
            vkCmdResetQueryPool(cmd, record->compaction_query, 0, 1);
            m_device.ray_query_functions().cmd_write_properties(cmd,
                                                                1,
                                                                &record->object,
                                                                VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                                                record->compaction_query,
                                                                0);
            record->compaction_written = true;
            record->compacted_size = 0;
        }
    }

    void vk_device::record_acceleration_structure_compaction(VkCommandBuffer cmd,
                                                             acceleration_structure target,
                                                             acceleration_structure source)
    {
        vk_acceleration_structure* destination = m_acceleration_structures.lookup(target.id);
        const vk_acceleration_structure* origin = m_acceleration_structures.lookup(source.id);
        if (destination == nullptr || origin == nullptr || !origin->built ||
            destination->descriptor.level != origin->descriptor.level)
        {
            LOG_ERR("compact_acceleration_structure: needs a built source and a compacted target of its level");
            return;
        }
        VkCopyAccelerationStructureInfoKHR copy{};
        copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
        copy.src = origin->object;
        copy.dst = destination->object;
        copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
        const PFN_vkCmdPipelineBarrier2 barrier = m_device.cmd_pipeline_barrier2();
        barrier_before_build(barrier, cmd);
        m_device.ray_query_functions().cmd_copy(cmd, &copy);
        barrier_after_build(barrier, cmd);
        destination->built = true;
        destination->built_instances = origin->built_instances;
    }
} // namespace rendering_engine::gpu::backend::vulkan
