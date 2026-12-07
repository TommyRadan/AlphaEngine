// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file acceleration_structure.cpp
 * @brief The device-free half of the acceleration structures: instance
 *        packing and the checks of descriptors and builds.
 */

#include <rendering_engine/gpu/acceleration_structure.hpp>

#include <string>

namespace rendering_engine::gpu
{
    packed_acceleration_structure_instance pack_instance(const acceleration_structure_instance& instance,
                                                         uint64_t bottom_level_address) noexcept
    {
        packed_acceleration_structure_instance packed{};
        for (size_t i = 0; i < instance.transform.size(); ++i)
        {
            packed.transform[i] = instance.transform[i];
        }
        packed.id_and_mask = (instance.instance_id & max_instance_id) | (static_cast<uint32_t>(instance.mask) << 24);
        // The shader-table offset is the low 24 bits, left 0; the flags
        // are the high 8.
        packed.offset_and_flags = (instance.flags & 0xffu) << 24;
        packed.bottom_level_address = bottom_level_address;
        return packed;
    }

    std::array<float, 12> instance_transform(const core::math::mat4& object_to_world) noexcept
    {
        // mat4 is column major: element (row r, column c) is m[c * 4 + r].
        std::array<float, 12> rows{};
        for (size_t r = 0; r < 3; ++r)
        {
            for (size_t c = 0; c < 4; ++c)
            {
                rows[r * 4 + c] = object_to_world.m[c * 4 + r];
            }
        }
        return rows;
    }

    std::string validate(const acceleration_structure_descriptor& descriptor)
    {
        if (descriptor.level == acceleration_structure_level::top)
        {
            if (descriptor.max_instances == 0)
            {
                return "a top-level structure needs a capacity of at least one instance";
            }
            if (!descriptor.geometries.empty())
            {
                return "a top-level structure has instances, not geometry";
            }
            return {};
        }
        if (descriptor.geometries.empty())
        {
            return "a bottom-level structure needs at least one geometry";
        }
        for (size_t i = 0; i < descriptor.geometries.size(); ++i)
        {
            const acceleration_structure_geometry& geometry = descriptor.geometries[i];
            const std::string which = "geometry " + std::to_string(i);
            if (!geometry.vertex_buffer.valid())
            {
                return which + " has no vertex buffer";
            }
            if (geometry.vertex_count == 0)
            {
                return which + " has no vertices";
            }
            if (geometry.vertex_stride < 3 * sizeof(float))
            {
                return which + "'s vertex stride is below the 12 bytes of a position";
            }
            if (geometry.vertex_offset % sizeof(float) != 0 || geometry.vertex_stride % sizeof(float) != 0)
            {
                return which + "'s positions are not on a four-byte boundary";
            }
            const uint32_t corners = geometry.index_buffer.valid() ? geometry.index_count : geometry.vertex_count;
            if (corners < 3 || corners % 3 != 0)
            {
                return which + (geometry.index_buffer.valid() ? "'s index count" : "'s vertex count") +
                       " is not a whole number of triangles";
            }
            const size_t index_size = geometry.index_type == index_format::uint16 ? 2 : 4;
            if (geometry.index_buffer.valid() && geometry.index_offset % index_size != 0)
            {
                return which + "'s index offset is not a multiple of the index size";
            }
        }
        if (descriptor.max_instances != 0)
        {
            return "a bottom-level structure has geometry, not instances";
        }
        return {};
    }

    std::string validate_update(const acceleration_structure_descriptor& descriptor)
    {
        if ((descriptor.flags & acceleration_structure_allow_update) == 0)
        {
            return "the structure was not created with acceleration_structure_allow_update";
        }
        return {};
    }

    std::string validate_instances(const acceleration_structure_descriptor& descriptor, size_t instance_count)
    {
        if (descriptor.level != acceleration_structure_level::top)
        {
            return "instances build a top-level structure";
        }
        if (instance_count > descriptor.max_instances)
        {
            return std::to_string(instance_count) + " instances exceed the structure's capacity of " +
                   std::to_string(descriptor.max_instances);
        }
        return {};
    }
} // namespace rendering_engine::gpu
