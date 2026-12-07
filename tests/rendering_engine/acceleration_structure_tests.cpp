// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_layout_tables.hpp>
#include <rendering_engine/gpu/bind_group.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    gpu::acceleration_structure_geometry triangles(uint32_t vertex_count, uint32_t index_count)
    {
        gpu::acceleration_structure_geometry geometry{};
        geometry.vertex_buffer.id = 1;
        geometry.vertex_count = vertex_count;
        geometry.vertex_stride = 32;
        if (index_count != 0)
        {
            geometry.index_buffer.id = 2;
            geometry.index_count = index_count;
        }
        return geometry;
    }

    gpu::acceleration_structure_descriptor bottom(gpu::acceleration_structure_geometry geometry)
    {
        gpu::acceleration_structure_descriptor descriptor{};
        descriptor.level = gpu::acceleration_structure_level::bottom;
        descriptor.geometries.push_back(geometry);
        return descriptor;
    }

    gpu::acceleration_structure_descriptor top(uint32_t capacity)
    {
        gpu::acceleration_structure_descriptor descriptor{};
        descriptor.level = gpu::acceleration_structure_level::top;
        descriptor.max_instances = capacity;
        return descriptor;
    }
} // namespace

TEST_CASE("acceleration structures: a packed instance has the layout Vulkan and Direct3D 12 read")
{
    // VkAccelerationStructureInstanceKHR / D3D12_RAYTRACING_INSTANCE_DESC:
    // the 3x4 transform, then id (24 bits) and mask (8), then the shader
    // table offset (24) and flags (8), then the address.
    CHECK(offsetof(gpu::packed_acceleration_structure_instance, transform) == 0);
    CHECK(offsetof(gpu::packed_acceleration_structure_instance, id_and_mask) == 48);
    CHECK(offsetof(gpu::packed_acceleration_structure_instance, offset_and_flags) == 52);
    CHECK(offsetof(gpu::packed_acceleration_structure_instance, bottom_level_address) == 56);

    gpu::acceleration_structure_instance instance{};
    for (size_t i = 0; i < instance.transform.size(); ++i)
    {
        instance.transform[i] = static_cast<float>(i) + 0.5f;
    }
    instance.instance_id = 0x123456;
    instance.mask = 0x81;
    instance.flags = gpu::instance_cull_disable | gpu::instance_force_opaque;
    const gpu::packed_acceleration_structure_instance packed = gpu::pack_instance(instance, 0xABCDEF0012345678ull);
    for (size_t i = 0; i < 12; ++i)
    {
        CHECK(packed.transform[i] == instance.transform[i]);
    }
    CHECK(packed.id_and_mask == 0x81123456u);
    // No shader table: the offset is 0, the flags in the top byte.
    CHECK(packed.offset_and_flags == 0x05000000u);
    CHECK(packed.bottom_level_address == 0xABCDEF0012345678ull);
}

TEST_CASE("acceleration structures: an instance id above 24 bits is cut, not spilled into the mask")
{
    gpu::acceleration_structure_instance instance{};
    instance.instance_id = 0xFF000001u;
    instance.mask = 0x01;
    CHECK(gpu::pack_instance(instance, 0).id_and_mask == 0x01000001u);
}

TEST_CASE("acceleration structures: the instance transform is the matrix's top three rows, row major")
{
    core::math::mat4 m{};
    // Column-major storage: element (row r, column c) at m[c * 4 + r].
    for (int c = 0; c < 4; ++c)
    {
        for (int r = 0; r < 4; ++r)
        {
            m.m[c * 4 + r] = static_cast<float>(r * 10 + c);
        }
    }
    const std::array<float, 12> rows = gpu::instance_transform(m);
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            CHECK(rows[static_cast<size_t>(r * 4 + c)] == static_cast<float>(r * 10 + c));
        }
    }
    // The identity gives the default instance transform.
    CHECK(gpu::instance_transform(core::math::mat4{}) == gpu::acceleration_structure_instance{}.transform);
}

TEST_CASE("acceleration structures: triangles are counted from the indices, else from the vertices")
{
    CHECK(gpu::triangle_count(triangles(4, 6)) == 2);
    CHECK(gpu::triangle_count(triangles(9, 0)) == 3);
}

TEST_CASE("acceleration structures: well-formed descriptors validate")
{
    CHECK(gpu::validate(bottom(triangles(4, 6))).empty());
    CHECK(gpu::validate(bottom(triangles(3, 0))).empty());
    CHECK(gpu::validate(top(16)).empty());
}

TEST_CASE("acceleration structures: malformed descriptors are refused with a reason")
{
    gpu::acceleration_structure_descriptor empty{};
    CHECK_FALSE(gpu::validate(empty).empty());

    CHECK_FALSE(gpu::validate(top(0)).empty());

    gpu::acceleration_structure_descriptor top_with_geometry = top(4);
    top_with_geometry.geometries.push_back(triangles(3, 0));
    CHECK_FALSE(gpu::validate(top_with_geometry).empty());

    gpu::acceleration_structure_geometry no_vertices = triangles(3, 0);
    no_vertices.vertex_buffer = {};
    CHECK(gpu::validate(bottom(no_vertices)).find("no vertex buffer") != std::string::npos);

    CHECK(gpu::validate(bottom(triangles(4, 5))).find("whole number of triangles") != std::string::npos);
    CHECK_FALSE(gpu::validate(bottom(triangles(4, 0))).empty());
    CHECK_FALSE(gpu::validate(bottom(triangles(0, 3))).empty());

    gpu::acceleration_structure_geometry narrow = triangles(3, 0);
    narrow.vertex_stride = 8;
    CHECK(gpu::validate(bottom(narrow)).find("stride") != std::string::npos);

    gpu::acceleration_structure_geometry misaligned = triangles(3, 0);
    misaligned.vertex_offset = 2;
    CHECK(gpu::validate(bottom(misaligned)).find("four-byte") != std::string::npos);

    gpu::acceleration_structure_geometry odd_index_offset = triangles(4, 6);
    odd_index_offset.index_type = gpu::index_format::uint32;
    odd_index_offset.index_offset = 2;
    CHECK_FALSE(gpu::validate(bottom(odd_index_offset)).empty());
    odd_index_offset.index_type = gpu::index_format::uint16;
    CHECK(gpu::validate(bottom(odd_index_offset)).empty());

    gpu::acceleration_structure_descriptor bottom_with_instances = bottom(triangles(3, 0));
    bottom_with_instances.max_instances = 2;
    CHECK_FALSE(gpu::validate(bottom_with_instances).empty());
}

TEST_CASE("acceleration structures: a refit needs a structure that allows updates")
{
    gpu::acceleration_structure_descriptor descriptor = bottom(triangles(3, 0));
    CHECK_FALSE(gpu::validate_update(descriptor).empty());
    descriptor.flags = gpu::acceleration_structure_allow_update;
    CHECK(gpu::validate_update(descriptor).empty());
}

TEST_CASE("acceleration structures: a top-level build stays within its capacity")
{
    CHECK(gpu::validate_instances(top(4), 0).empty());
    CHECK(gpu::validate_instances(top(4), 4).empty());
    CHECK(gpu::validate_instances(top(4), 5).find("capacity of 4") != std::string::npos);
    CHECK_FALSE(gpu::validate_instances(bottom(triangles(3, 0)), 1).empty());
}

TEST_CASE("acceleration structures: sizes align up to a power of two, and not at all for 0 or 1")
{
    CHECK(gpu::align_acceleration_structure_size(0, 256) == 0);
    CHECK(gpu::align_acceleration_structure_size(1, 256) == 256);
    CHECK(gpu::align_acceleration_structure_size(256, 256) == 256);
    CHECK(gpu::align_acceleration_structure_size(257, 256) == 512);
    CHECK(gpu::align_acceleration_structure_size(77, 1) == 77);
    CHECK(gpu::align_acceleration_structure_size(77, 0) == 77);
}

TEST_CASE("acceleration structures: direct3d 12 gives a structure a view in its group's table and no sampler")
{
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;
    gpu::bind_group_layout_descriptor descriptor{};
    gpu::bind_group_layout_entry structure{};
    structure.binding = 0;
    structure.kind = gpu::binding_kind::acceleration_structure;
    gpu::bind_group_layout_entry results{};
    results.binding = 1;
    results.kind = gpu::binding_kind::storage_texture;
    descriptor.entries = {structure, results};
    const d3d12::d3d12_layout_tables tables = d3d12::make_layout_tables(descriptor);
    REQUIRE(tables.slots.size() == 2);
    CHECK(tables.slots[0].table_slot == 0);
    CHECK(tables.slots[0].sampler_slot == UINT32_MAX);
    CHECK(tables.slots[1].table_slot == 1);
    CHECK(tables.table_size == 2);
    CHECK(tables.sampler_table_size == 0);
}
