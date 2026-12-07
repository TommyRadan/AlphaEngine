// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_argument_layout.hpp
 * @brief How the Metal backend binds what the engine's shaders read, and
 *        the argument-buffer layout of a bind group.
 *
 * @section mtl_binding Binding model on Metal
 *
 * The engine's shaders are SPIR-V with explicit @c (set, binding)
 * decorations (gpu/bind_group.hpp). On Metal:
 *   - **Bind group @c g** is a Tier 2 argument buffer at buffer index
 *     @c g of every stage. Its members are the layout's slots in
 *     ascending binding order, one member each, a @c texture slot taking
 *     two (the texture, then its sampler, which the shader declares at
 *     @c sampler_binding(b); one, for a texture without its own sampler),
 *     so member @c k holds slot @c k's resource:
 *     a buffer's GPU address, a texture's or a sampler's resource ID,
 *     eight bytes each (@ref argument_member_size). Every shader of a
 *     pipeline declares every member of every group it reads, padding
 *     what it does not use (SPIRV-Cross's
 *     @c pad_argument_buffer_resources), so one argument buffer serves
 *     every stage and every pipeline built against the layout.
 *   - **A dynamic offset** (@c has_dynamic_offset) is added to the
 *     buffer's address by the shader, from a table of offsets at
 *     @ref dynamic_offset_buffer_index: entry @c g * 8 + @c n holds the
 *     offset of group @c g's @c n-th dynamic slot (@ref
 *     max_dynamic_offsets_per_group per group).
 *   - **The push-constant block** is bytes at
 *     @ref push_constant_buffer_index.
 *   - **Vertex buffer slot @c s** is buffer index
 *     @ref vertex_buffer_base_index + @c s, and an attribute keeps its
 *     location.
 *
 * The layout logic runs without a device and is unit-tested on every
 * platform; the translation (mtl_shader_translate.hpp) follows it.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::metal
{
    /// @brief The buffer index of the push-constant bytes in every stage.
    constexpr uint32_t push_constant_buffer_index = 4;

    /// @brief The buffer index of the dynamic-offset table in every stage.
    constexpr uint32_t dynamic_offset_buffer_index = 5;

    /// @brief The buffer index the sizes of runtime-sized storage buffers go to, when a shader asks for them.
    constexpr uint32_t buffer_size_buffer_index = 6;

    /// @brief The buffer index of vertex buffer slot 0; slot @c s is at this plus @c s.
    constexpr uint32_t vertex_buffer_base_index = 16;

    /// @brief The vertex buffer slots a pipeline may use.
    constexpr uint32_t max_vertex_buffers = 8;

    /// @brief The dynamic offsets one bind group may take.
    constexpr uint32_t max_dynamic_offsets_per_group = 8;

    /// @brief Entries of the dynamic-offset table.
    constexpr uint32_t dynamic_offset_count = max_bind_groups * max_dynamic_offsets_per_group;

    /// @brief Bytes one argument-buffer member takes: a GPU address or a resource ID.
    constexpr uint32_t argument_member_size = 8;

    /// @brief One slot of a bind group layout, as its argument buffer holds it.
    struct argument_slot
    {
        uint32_t binding{0};
        binding_kind kind{binding_kind::uniform_buffer};
        texture_dimension dimension{texture_dimension::d2};
        storage_access access{storage_access::read_write};
        shader_stages stages{shader_stages_default};
        /// The member that holds the resource.
        uint32_t member{0};
        /// Whether a texture slot has a sampler member of its own (see bind_group_layout_entry::own_sampler).
        bool has_sampler{false};
        /// A texture slot's sampler member, right after the texture's, when it has one.
        uint32_t sampler_member{0};
        /// For a slot with a dynamic offset, its entry in the group's part of the offset table.
        bool dynamic_offset{false};
        uint32_t dynamic_index{0};
    };

    /// @brief The argument buffer of a bind group layout.
    struct argument_layout
    {
        /// The slots that take members, in ascending binding order.
        std::vector<argument_slot> slots;
        /// The members of the argument buffer.
        uint32_t member_count{0};
        /// How many slots take a dynamic offset.
        uint32_t dynamic_count{0};
    };

    /**
     * @brief The argument buffer of @p descriptor, or nothing, with the
     *        reason in @p error, for a layout Metal cannot hold (more
     *        dynamic offsets than @ref max_dynamic_offsets_per_group).
     *
     * A @c sampler entry takes no member of its own: it names the sampler
     * of the texture slot at its binding. A texture slot without its own
     * sampler takes the texture's member alone.
     */
    std::optional<argument_layout> make_argument_layout(const bind_group_layout_descriptor& descriptor,
                                                        std::string& error);

    /**
     * @brief @p msl with every acceleration structure of an argument buffer
     *        held in its member itself, as a resource ID, which is how a
     *        bind group writes it.
     *
     * Older SPIRV-Cross releases (the Vulkan SDK's 1.3.296 among them) emit
     * an acceleration structure member as a pointer to one and read it
     * through that pointer; newer ones emit the structure itself. This
     * rewrites the pointer form into the direct one, member and reads
     * alike, so either release serves the same argument layout, and leaves
     * source that has no such member as it is.
     */
    std::string inline_acceleration_structure_members(std::string msl);
} // namespace rendering_engine::gpu::backend::metal
