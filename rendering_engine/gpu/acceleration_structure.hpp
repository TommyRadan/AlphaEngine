// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file acceleration_structure.hpp
 * @brief Ray-tracing acceleration structures: the descriptors a device
 *        creates them from, the instances a top-level structure is built
 *        over, and the device-free arithmetic every backend shares.
 *
 * @section acceleration_structures Acceleration structures
 *
 * A device with @c device_features::ray_query builds acceleration
 * structures and lets compute and pixel shaders trace rays through them
 * with inline ray queries (HLSL @c RayQuery, @c TraceRayInline). There
 * are two levels:
 *   - a **bottom-level** structure over triangle geometry: one or more
 *     @ref acceleration_structure_geometry, each a run of positions
 *     (three floats at the start of every vertex) in a vertex buffer and,
 *     optionally, the indices that make triangles of them, the buffers
 *     created with @c buffer_usage_acceleration_structure_input;
 *   - a **top-level** structure over instances of bottom-level ones
 *     (@ref acceleration_structure_instance: an object-to-world transform,
 *     an id the shader reads as @c InstanceID(), a visibility mask and
 *     flags), at most @ref acceleration_structure_descriptor::max_instances.
 *
 * @c device::create_acceleration_structure sizes the structure's storage
 * and its scratch memory from its descriptor; nothing is built until a
 * command encoder records @c build_bottom_level or @c build_top_level,
 * which the device orders after every earlier write in the command buffer
 * and before every later read. A structure created with
 * @ref acceleration_structure_allow_update can be refit in place
 * (@ref acceleration_structure_build_mode::update) after its vertices or
 * its instances' transforms moved, as long as the geometry's shape (the
 * counts, the instance count, the bottom-level structures named) stays.
 * One created with @ref acceleration_structure_allow_compaction has its
 * compacted size read back once the frame that built it finished
 * (@c device::acceleration_structure_compacted_size, 0 until then):
 * @c device::create_compacted_acceleration_structure then makes a
 * structure of that size, and @c command_encoder::compact_acceleration_structure
 * copies the built one into it, after which the original may be
 * destroyed.
 *
 * A shader reads a top-level structure through a bind-group slot of the
 * kind @c binding_kind::acceleration_structure (HLSL
 * @c RaytracingAccelerationStructure). The structure's object stays the
 * same across builds and updates, so a bind group made over it once
 * serves every later build.
 *
 * Without @c device_features::ray_query no structure is created (the
 * calls return an invalid handle and log why), and a caller takes its
 * fallback path instead.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    struct acceleration_structure_tag
    {
    };
    using acceleration_structure = handle<acceleration_structure_tag>;

    enum class acceleration_structure_level
    {
        bottom,
        top,
    };

    using acceleration_structure_flags = uint32_t;
    // The structure can be refit in place after its geometry or its
    // instances moved (@ref acceleration_structure_build_mode::update).
    constexpr acceleration_structure_flags acceleration_structure_allow_update = 1u << 0;
    // The structure's compacted size is read back after its build, so a
    // compacted copy can replace it.
    constexpr acceleration_structure_flags acceleration_structure_allow_compaction = 1u << 1;
    // Build faster at the cost of slower traces (a structure rebuilt every
    // frame); without it the build prefers fast traces.
    constexpr acceleration_structure_flags acceleration_structure_prefer_fast_build = 1u << 2;

    enum class acceleration_structure_build_mode
    {
        // Build from scratch.
        build,
        // Refit a structure built before with the same shape; needs
        // @ref acceleration_structure_allow_update.
        update,
    };

    /**
     * @brief Triangle geometry of a bottom-level structure: positions as
     *        three floats at @c vertex_offset + i * @c vertex_stride of
     *        @c vertex_buffer and, with an index buffer, the triangles its
     *        indices make of them; without one every three vertices are a
     *        triangle.
     */
    struct acceleration_structure_geometry
    {
        buffer vertex_buffer{};
        size_t vertex_offset{0};
        uint32_t vertex_stride{12};
        uint32_t vertex_count{0};

        buffer index_buffer{};
        size_t index_offset{0};
        uint32_t index_count{0};
        index_format index_type{index_format::uint32};

        // No any-hit work: every hit is accepted (the ray query's
        // candidates are committed hits).
        bool opaque{true};
    };

    struct acceleration_structure_descriptor
    {
        acceleration_structure_level level{acceleration_structure_level::bottom};
        acceleration_structure_flags flags{0};
        // A bottom-level structure's geometry, which every build reads.
        std::vector<acceleration_structure_geometry> geometries;
        // A top-level structure's capacity: the most instances a build may
        // name.
        uint32_t max_instances{0};
        // A name for debuggers and the log; may be null.
        const char* debug_name{nullptr};
    };

    using acceleration_structure_instance_flags = uint32_t;
    // The instance's triangles are hit from both sides.
    constexpr acceleration_structure_instance_flags instance_cull_disable = 1u << 0;
    // The instance's front faces are wound clockwise instead.
    constexpr acceleration_structure_instance_flags instance_flip_facing = 1u << 1;
    // Every geometry of the instance is opaque, whatever it declares.
    constexpr acceleration_structure_instance_flags instance_force_opaque = 1u << 2;
    // Every geometry of the instance is non-opaque, whatever it declares.
    constexpr acceleration_structure_instance_flags instance_force_non_opaque = 1u << 3;

    // The most an instance id may hold: 24 bits.
    constexpr uint32_t max_instance_id = (1u << 24) - 1u;

    /**
     * @brief One instance of a top-level structure.
     *
     * @c transform is the object-to-world matrix's top three rows, row
     * major (@ref instance_transform makes it from a @c core::math::mat4).
     */
    struct acceleration_structure_instance
    {
        std::array<float, 12> transform{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        // What the shader reads as InstanceID(); at most max_instance_id.
        uint32_t instance_id{0};
        // A ray hits the instance when its mask and the ray's share a bit.
        uint8_t mask{0xff};
        acceleration_structure_instance_flags flags{0};
        acceleration_structure bottom_level{};
    };

    /**
     * @brief An instance as Vulkan (@c VkAccelerationStructureInstanceKHR)
     *        and Direct3D 12 (@c D3D12_RAYTRACING_INSTANCE_DESC) both read
     *        it: 64 bytes, the row-major 3x4 transform, the id and mask, the
     *        shader-table offset (always 0: inline ray queries have no
     *        shader table) and flags, and the bottom-level structure's
     *        device address.
     */
    struct packed_acceleration_structure_instance
    {
        float transform[12];
        uint32_t id_and_mask;
        uint32_t offset_and_flags;
        uint64_t bottom_level_address;
    };
    static_assert(sizeof(packed_acceleration_structure_instance) == 64);

    // Alignment of the buffer instances are read from (Vulkan and
    // Direct3D 12 both require 16 bytes).
    constexpr size_t acceleration_structure_instance_alignment = 16;

    /**
     * @brief Packs @p instance for a backend that reads the Vulkan /
     *        Direct3D 12 layout, its bottom-level structure at
     *        @p bottom_level_address. The id is cut to 24 bits.
     */
    ALPHA_API packed_acceleration_structure_instance pack_instance(const acceleration_structure_instance& instance,
                                                                   uint64_t bottom_level_address) noexcept;

    /**
     * @brief The top three rows of @p object_to_world, row major, as
     *        @ref acceleration_structure_instance::transform holds them.
     */
    ALPHA_API std::array<float, 12> instance_transform(const core::math::mat4& object_to_world) noexcept;

    /**
     * @brief The triangles @p geometry describes: its indices over three,
     *        or its vertices over three without an index buffer.
     */
    constexpr uint32_t triangle_count(const acceleration_structure_geometry& geometry) noexcept
    {
        return (geometry.index_buffer.valid() ? geometry.index_count : geometry.vertex_count) / 3u;
    }

    /**
     * @brief Why @p descriptor cannot make a structure, or an empty string
     *        when it can: a bottom-level structure needs geometry, each with
     *        a vertex buffer, at least one triangle, a whole number of them,
     *        a stride of at least the three floats a position takes, and a
     *        vertex offset on a four-byte boundary; a top-level structure
     *        needs a capacity and no geometry of its own.
     */
    ALPHA_API std::string validate(const acceleration_structure_descriptor& descriptor);

    /**
     * @brief Why a refit of a structure created from @p descriptor cannot
     *        run, or an empty string when it can: the structure must allow
     *        updates.
     */
    ALPHA_API std::string validate_update(const acceleration_structure_descriptor& descriptor);

    /**
     * @brief Why a top-level build of @p instance_count instances into a
     *        structure created from @p descriptor cannot run, or an empty
     *        string when it can.
     */
    ALPHA_API std::string validate_instances(const acceleration_structure_descriptor& descriptor,
                                             size_t instance_count);

    /** @brief @p value rounded up to a multiple of @p alignment (a power of two, or 0 / 1 for none). */
    constexpr uint64_t align_acceleration_structure_size(uint64_t value, uint64_t alignment) noexcept
    {
        return alignment <= 1 ? value : (value + alignment - 1) & ~(alignment - 1);
    }
} // namespace rendering_engine::gpu
