// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_device_acceleration_structure.cpp
 * @brief @c mtl_device's acceleration structures (@c MTL::AccelerationStructure):
 *        primitive structures over triangle geometry, instance structures
 *        over them, their builds, refits and compacting copies on an
 *        acceleration structure command encoder, the compacted-size
 *        read-back, and the residency of the structures a bind group names.
 *
 * Every structure owns its scratch (sized for the larger of a build and a
 * refit) and, at the top level, an instance buffer in shared memory with one
 * region per frame slot, written as user-ID instance descriptors so a shader
 * reads the instance's id (HLSL @c CommittedInstanceID, MSL
 * @c get_committed_user_instance_id) as on the other backends. Metal tracks
 * the hazards of every resource the device makes, so a build needs no
 * barrier. An instance structure reads the primitive structures it names
 * without naming them in an argument buffer, so a pass that traces it makes
 * each of them resident too (acceleration_structure_residents).
 */

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        MTL::AccelerationStructureUsage usage_of(acceleration_structure_flags flags)
        {
            MTL::AccelerationStructureUsage usage = MTL::AccelerationStructureUsageNone;
            if ((flags & acceleration_structure_allow_update) != 0u)
            {
                usage |= MTL::AccelerationStructureUsageRefit;
            }
            if ((flags & acceleration_structure_prefer_fast_build) != 0u)
            {
                usage |= MTL::AccelerationStructureUsagePreferFastBuild;
            }
            return usage;
        }

        const char* name_of(const acceleration_structure_descriptor& descriptor)
        {
            return descriptor.debug_name != nullptr ? descriptor.debug_name : "(unnamed)";
        }

        MTL::AccelerationStructureInstanceOptions options_of(acceleration_structure_instance_flags flags)
        {
            uint32_t options = MTL::AccelerationStructureInstanceOptionNone;
            if ((flags & instance_cull_disable) != 0u)
            {
                options |= MTL::AccelerationStructureInstanceOptionDisableTriangleCulling;
            }
            if ((flags & instance_flip_facing) != 0u)
            {
                options |= MTL::AccelerationStructureInstanceOptionTriangleFrontFacingWindingCounterClockwise;
            }
            if ((flags & instance_force_opaque) != 0u)
            {
                options |= MTL::AccelerationStructureInstanceOptionOpaque;
            }
            if ((flags & instance_force_non_opaque) != 0u)
            {
                options |= MTL::AccelerationStructureInstanceOptionNonOpaque;
            }
            return static_cast<MTL::AccelerationStructureInstanceOptions>(options);
        }

        // The instance's transform, row-major 3x4, as Metal's four packed
        // columns of three.
        MTL::PackedFloat4x3 transform_of(const acceleration_structure_instance& instance)
        {
            MTL::PackedFloat4x3 matrix{};
            for (int column = 0; column < 4; ++column)
            {
                for (int row = 0; row < 3; ++row)
                {
                    matrix.columns[column][row] = instance.transform[static_cast<size_t>(row * 4 + column)];
                }
            }
            return matrix;
        }
    } // namespace

    MTL::AccelerationStructureDescriptor*
    mtl_device::describe(const mtl_acceleration_structure& record, uint32_t instance_count, uint64_t instance_offset)
    {
        if (record.descriptor.level == acceleration_structure_level::top)
        {
            MTL::InstanceAccelerationStructureDescriptor* const descriptor =
                MTL::InstanceAccelerationStructureDescriptor::descriptor();
            descriptor->setUsage(usage_of(record.descriptor.flags));
            descriptor->setInstanceDescriptorType(MTL::AccelerationStructureInstanceDescriptorTypeUserID);
            descriptor->setInstanceDescriptorStride(sizeof(MTL::AccelerationStructureUserIDInstanceDescriptor));
            descriptor->setInstanceCount(instance_count);
            if (record.instances != nullptr)
            {
                descriptor->setInstanceDescriptorBuffer(record.instances);
                descriptor->setInstanceDescriptorBufferOffset(instance_offset);
            }
            std::vector<const NS::Object*> bottom_levels(record.bottom_levels.begin(), record.bottom_levels.end());
            descriptor->setInstancedAccelerationStructures(
                NS::Array::array(bottom_levels.data(), static_cast<NS::UInteger>(bottom_levels.size())));
            return descriptor;
        }
        std::vector<const NS::Object*> geometries;
        for (const acceleration_structure_geometry& geometry : record.descriptor.geometries)
        {
            const mtl_buffer* vertices = m_buffers.lookup(geometry.vertex_buffer.id);
            const mtl_buffer* indices =
                geometry.index_buffer.valid() ? m_buffers.lookup(geometry.index_buffer.id) : nullptr;
            if (vertices == nullptr || vertices->buffer == nullptr ||
                (geometry.index_buffer.valid() && (indices == nullptr || indices->buffer == nullptr)))
            {
                return nullptr;
            }
            MTL::AccelerationStructureTriangleGeometryDescriptor* const triangles =
                MTL::AccelerationStructureTriangleGeometryDescriptor::descriptor();
            triangles->setVertexBuffer(vertices->buffer);
            triangles->setVertexBufferOffset(vertices->offset + geometry.vertex_offset);
            triangles->setVertexStride(geometry.vertex_stride);
            triangles->setVertexFormat(MTL::AttributeFormatFloat3);
            if (indices != nullptr)
            {
                triangles->setIndexBuffer(indices->buffer);
                triangles->setIndexBufferOffset(indices->offset + geometry.index_offset);
                triangles->setIndexType(geometry.index_type == index_format::uint16 ? MTL::IndexTypeUInt16
                                                                                    : MTL::IndexTypeUInt32);
            }
            triangles->setTriangleCount(triangle_count(geometry));
            triangles->setOpaque(geometry.opaque);
            geometries.push_back(triangles);
        }
        MTL::PrimitiveAccelerationStructureDescriptor* const descriptor =
            MTL::PrimitiveAccelerationStructureDescriptor::descriptor();
        descriptor->setUsage(usage_of(record.descriptor.flags));
        descriptor->setGeometryDescriptors(
            NS::Array::array(geometries.data(), static_cast<NS::UInteger>(geometries.size())));
        return descriptor;
    }

    void mtl_device::release_acceleration_structure(mtl_acceleration_structure& record)
    {
        // A frame in flight may still trace through it or build it.
        release_deferred(record.structure);
        release_deferred(record.scratch);
        release_deferred(record.instances);
        release_deferred(record.compacted_size_buffer);
        if (record.compaction_commands != nullptr)
        {
            record.compaction_commands->release();
        }
        m_buffer_bytes -= std::min(m_buffer_bytes, record.memory_bytes);
        record = {};
    }

    acceleration_structure
    mtl_device::create_acceleration_structure(const acceleration_structure_descriptor& descriptor)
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
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_acceleration_structure record{};
        record.descriptor = descriptor;
        // The name is the caller's; it need not outlive this call.
        record.descriptor.debug_name = nullptr;
        if (descriptor.level == acceleration_structure_level::top)
        {
            record.instance_region_stride =
                align_acceleration_structure_size(static_cast<uint64_t>(descriptor.max_instances) *
                                                      sizeof(MTL::AccelerationStructureUserIDInstanceDescriptor),
                                                  acceleration_structure_instance_alignment);
            record.instances = m_device->newBuffer(record.instance_region_stride * max_frames_in_flight,
                                                   MTL::ResourceStorageModeShared);
        }
        MTL::AccelerationStructureDescriptor* const sizing =
            describe(record, descriptor.level == acceleration_structure_level::top ? descriptor.max_instances : 0, 0);
        if (sizing == nullptr || (descriptor.level == acceleration_structure_level::top && record.instances == nullptr))
        {
            LOG_ERR("create_acceleration_structure %s: a geometry names a buffer that does not exist, or the "
                    "instance buffer could not be made",
                    name_of(descriptor));
            release_acceleration_structure(record);
            pool->release();
            return {};
        }
        const MTL::AccelerationStructureSizes sizes = m_device->accelerationStructureSizes(sizing);
        uint64_t scratch = sizes.buildScratchBufferSize;
        if ((descriptor.flags & acceleration_structure_allow_update) != 0u)
        {
            scratch = std::max<uint64_t>(scratch, sizes.refitScratchBufferSize);
        }
        record.structure = m_device->newAccelerationStructure(sizes.accelerationStructureSize);
        record.scratch = m_device->newBuffer(std::max<uint64_t>(scratch, 1), MTL::ResourceStorageModePrivate);
        if ((descriptor.flags & acceleration_structure_allow_compaction) != 0u)
        {
            record.compacted_size_buffer = m_device->newBuffer(sizeof(uint32_t), MTL::ResourceStorageModeShared);
        }
        if (record.structure == nullptr || record.scratch == nullptr ||
            ((descriptor.flags & acceleration_structure_allow_compaction) != 0u &&
             record.compacted_size_buffer == nullptr))
        {
            LOG_ERR("create_acceleration_structure %s: allocation failed", name_of(descriptor));
            release_acceleration_structure(record);
            pool->release();
            return {};
        }
        if (descriptor.debug_name != nullptr)
        {
            record.structure->setLabel(NS::String::string(descriptor.debug_name, NS::UTF8StringEncoding));
        }
        record.memory_bytes =
            sizes.accelerationStructureSize + scratch + (record.instances != nullptr ? record.instances->length() : 0);
        m_buffer_bytes += record.memory_bytes;
        pool->release();
        return acceleration_structure{m_acceleration_structures.insert(std::move(record))};
    }

    void mtl_device::destroy(acceleration_structure handle)
    {
        if (mtl_acceleration_structure* record = m_acceleration_structures.lookup(handle.id); record != nullptr)
        {
            release_acceleration_structure(*record);
            m_acceleration_structures.remove(handle.id);
        }
    }

    uint64_t mtl_device::acceleration_structure_compacted_size(acceleration_structure source)
    {
        mtl_acceleration_structure* record = m_acceleration_structures.lookup(source.id);
        if (record == nullptr || record->compacted_size_buffer == nullptr)
        {
            return 0;
        }
        if (record->compaction_commands != nullptr &&
            record->compaction_commands->status() == MTL::CommandBufferStatusCompleted)
        {
            uint32_t size = 0;
            std::memcpy(&size, record->compacted_size_buffer->contents(), sizeof(size));
            record->compacted_size = size;
            record->compaction_commands->release();
            record->compaction_commands = nullptr;
        }
        return record->compacted_size;
    }

    acceleration_structure mtl_device::create_compacted_acceleration_structure(acceleration_structure source)
    {
        const uint64_t size = acceleration_structure_compacted_size(source);
        const mtl_acceleration_structure* original = m_acceleration_structures.lookup(source.id);
        if (original == nullptr || size == 0)
        {
            LOG_ERR("create_compacted_acceleration_structure: the source's compacted size is not known yet");
            return {};
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_acceleration_structure record{};
        record.descriptor = original->descriptor;
        // The copy is compacted already; it reports no size of its own.
        record.descriptor.flags &= ~acceleration_structure_allow_compaction;
        record.structure = m_device->newAccelerationStructure(size);
        if ((record.descriptor.flags & acceleration_structure_allow_update) != 0u && original->scratch != nullptr)
        {
            record.scratch = m_device->newBuffer(original->scratch->length(), MTL::ResourceStorageModePrivate);
        }
        if (record.descriptor.level == acceleration_structure_level::top)
        {
            record.instance_region_stride = original->instance_region_stride;
            record.instances = m_device->newBuffer(record.instance_region_stride * max_frames_in_flight,
                                                   MTL::ResourceStorageModeShared);
        }
        if (record.structure == nullptr ||
            (record.descriptor.level == acceleration_structure_level::top && record.instances == nullptr))
        {
            LOG_ERR("create_compacted_acceleration_structure: allocation failed");
            release_acceleration_structure(record);
            pool->release();
            return {};
        }
        record.memory_bytes = size + (record.scratch != nullptr ? record.scratch->length() : 0) +
                              (record.instances != nullptr ? record.instances->length() : 0);
        m_buffer_bytes += record.memory_bytes;
        pool->release();
        return acceleration_structure{m_acceleration_structures.insert(std::move(record))};
    }

    void mtl_device::encode_bottom_level_build(MTL::CommandBuffer* commands,
                                               acceleration_structure target,
                                               acceleration_structure_build_mode mode)
    {
        mtl_acceleration_structure* record = m_acceleration_structures.lookup(target.id);
        if (commands == nullptr || record == nullptr || record->structure == nullptr ||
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
            if (!record->built || record->scratch == nullptr)
            {
                LOG_ERR("build_bottom_level: a structure is built before it is refit");
                return;
            }
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::AccelerationStructureDescriptor* const descriptor = describe(*record, 0, 0);
        if (descriptor == nullptr)
        {
            LOG_ERR("build_bottom_level: a geometry's buffer was destroyed");
            pool->release();
            return;
        }
        flush_transfers();
        if (MTL::AccelerationStructureCommandEncoder* const encoder = commands->accelerationStructureCommandEncoder();
            encoder != nullptr)
        {
            if (update)
            {
                encoder->refitAccelerationStructure(record->structure, descriptor, nullptr, record->scratch, 0);
            }
            else
            {
                encoder->buildAccelerationStructure(record->structure, descriptor, record->scratch, 0);
                if (record->compacted_size_buffer != nullptr)
                {
                    encoder->writeCompactedAccelerationStructureSize(
                        record->structure, record->compacted_size_buffer, 0);
                    if (record->compaction_commands != nullptr)
                    {
                        record->compaction_commands->release();
                    }
                    commands->retain();
                    record->compaction_commands = commands;
                    record->compacted_size = 0;
                }
            }
            encoder->endEncoding();
            record->built = true;
        }
        pool->release();
    }

    void mtl_device::encode_top_level_build(MTL::CommandBuffer* commands,
                                            acceleration_structure target,
                                            std::span<const acceleration_structure_instance> instances,
                                            acceleration_structure_build_mode mode)
    {
        mtl_acceleration_structure* record = m_acceleration_structures.lookup(target.id);
        if (commands == nullptr || record == nullptr || record->structure == nullptr || record->instances == nullptr)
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
            if (!record->built || record->built_instances != instances.size() || record->scratch == nullptr)
            {
                LOG_ERR("build_top_level: a refit keeps the instance count of the build it refits");
                return;
            }
        }

        // Each distinct bottom-level structure once, in the order the
        // instances first name it; an instance indexes this list.
        std::vector<MTL::AccelerationStructure*> bottom_levels;
        std::vector<uint32_t> indices(instances.size(), 0);
        std::vector<bool> active(instances.size(), false);
        bool reported = false;
        for (size_t i = 0; i < instances.size(); ++i)
        {
            const mtl_acceleration_structure* bottom = m_acceleration_structures.lookup(instances[i].bottom_level.id);
            if (bottom == nullptr || bottom->descriptor.level != acceleration_structure_level::bottom ||
                !bottom->built || bottom->structure == nullptr)
            {
                if (!reported)
                {
                    LOG_WRN("build_top_level: instance %zu names no built bottom-level structure; it is left out", i);
                    reported = true;
                }
                continue;
            }
            const auto found = std::find(bottom_levels.begin(), bottom_levels.end(), bottom->structure);
            indices[i] = static_cast<uint32_t>(found - bottom_levels.begin());
            if (found == bottom_levels.end())
            {
                bottom_levels.push_back(bottom->structure);
            }
            active[i] = true;
        }
        if (update && bottom_levels != record->bottom_levels)
        {
            LOG_ERR("build_top_level: a refit keeps the bottom-level structures of the build it refits");
            return;
        }

        // This frame slot's region: a frame in flight reads its own.
        const uint64_t region = record->instance_region_stride * m_frame_slot;
        auto* const descriptors = reinterpret_cast<MTL::AccelerationStructureUserIDInstanceDescriptor*>(
            static_cast<std::byte*>(record->instances->contents()) + region);
        for (size_t i = 0; i < instances.size(); ++i)
        {
            MTL::AccelerationStructureUserIDInstanceDescriptor& out = descriptors[i];
            out = {};
            out.transformationMatrix = transform_of(instances[i]);
            out.options = options_of(instances[i].flags);
            // An instance without a structure is masked out of every ray.
            out.mask = active[i] ? instances[i].mask : 0u;
            out.intersectionFunctionTableOffset = 0;
            out.accelerationStructureIndex = indices[i];
            out.userID = instances[i].instance_id & max_instance_id;
        }
        // With no bottom-level structure to index, the structure is built
        // empty: every ray misses it.
        const uint32_t built_count = bottom_levels.empty() ? 0u : static_cast<uint32_t>(instances.size());
        record->bottom_levels = std::move(bottom_levels);

        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::AccelerationStructureDescriptor* const descriptor = describe(*record, built_count, region);
        flush_transfers();
        if (MTL::AccelerationStructureCommandEncoder* const encoder = commands->accelerationStructureCommandEncoder();
            encoder != nullptr && descriptor != nullptr)
        {
            for (MTL::AccelerationStructure* bottom : record->bottom_levels)
            {
                encoder->useResource(bottom, MTL::ResourceUsageRead);
            }
            if (update)
            {
                encoder->refitAccelerationStructure(record->structure, descriptor, nullptr, record->scratch, 0);
            }
            else
            {
                encoder->buildAccelerationStructure(record->structure, descriptor, record->scratch, 0);
                if (record->compacted_size_buffer != nullptr)
                {
                    encoder->writeCompactedAccelerationStructureSize(
                        record->structure, record->compacted_size_buffer, 0);
                    if (record->compaction_commands != nullptr)
                    {
                        record->compaction_commands->release();
                    }
                    commands->retain();
                    record->compaction_commands = commands;
                    record->compacted_size = 0;
                }
            }
            encoder->endEncoding();
            record->built = true;
            record->built_instances = static_cast<uint32_t>(instances.size());
        }
        pool->release();
    }

    void mtl_device::encode_acceleration_structure_compaction(MTL::CommandBuffer* commands,
                                                              acceleration_structure target,
                                                              acceleration_structure source)
    {
        mtl_acceleration_structure* destination = m_acceleration_structures.lookup(target.id);
        const mtl_acceleration_structure* origin = m_acceleration_structures.lookup(source.id);
        if (commands == nullptr || destination == nullptr || origin == nullptr || !origin->built ||
            destination->structure == nullptr || destination->descriptor.level != origin->descriptor.level)
        {
            LOG_ERR("compact_acceleration_structure: needs a built source and a compacted target of its level");
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        if (MTL::AccelerationStructureCommandEncoder* const encoder = commands->accelerationStructureCommandEncoder();
            encoder != nullptr)
        {
            encoder->copyAndCompactAccelerationStructure(origin->structure, destination->structure);
            encoder->endEncoding();
            destination->built = true;
            destination->built_instances = origin->built_instances;
            destination->bottom_levels = origin->bottom_levels;
        }
        pool->release();
    }

    void mtl_device::acceleration_structure_residents(const mtl_bind_group& group, std::vector<mtl_bound_resource>& out)
    {
        for (const auto& [id, stages] : group.acceleration_structures)
        {
            const mtl_acceleration_structure* record = m_acceleration_structures.lookup(id);
            if (record == nullptr || record->structure == nullptr)
            {
                continue;
            }
            out.push_back({record->structure, false, stages});
            for (MTL::AccelerationStructure* bottom : record->bottom_levels)
            {
                out.push_back({bottom, false, stages});
            }
        }
    }
} // namespace rendering_engine::gpu::backend::metal
