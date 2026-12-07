// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file bind_group.hpp
 * @brief The portable binding model: bind-group layouts, bind groups and
 *        the limits every backend meets.
 *
 * @section binding_model The binding model
 *
 * A pipeline reads its resources through up to @ref max_bind_groups bind
 * groups plus one push-constant block of at most
 * @c min_push_constants_size (128) bytes (pipeline.hpp). A bind group is
 * an immutable table of resources written once from a
 * @ref bind_group_descriptor against a @ref bind_group_layout, and bound
 * whole with @c set_bind_group at the group index the pipeline's layout
 * list gives it. Its slots are identified by binding number, which the
 * shader names with explicit @c layout(set, binding) decorations, so no
 * reflection happens at pipeline creation. Every number in a layout is
 * below @ref max_binding_number.
 *
 * The slot kinds (@ref binding_kind) are the ones every target API can
 * express directly:
 *   - @c uniform_buffer: a std140 constant block over a range of a
 *     buffer, static or, with @ref bind_group_layout_entry::has_dynamic_offset,
 *     taking a byte offset at bind time so one group over one large
 *     buffer serves many draws that each read their own slice;
 *   - @c storage_buffer: a std430 read or read-write buffer range;
 *   - @c texture: a sampled image, read through a separate sampler;
 *   - @c sampler: the sampler state a @c texture slot is read through;
 *   - @c acceleration_structure: a top-level acceleration structure a
 *     shader traces rays through (gpu/acceleration_structure.hpp), on a
 *     device with @c device_features::ray_query;
 *   - @c storage_texture: one mip level of an image, read and written
 *     without a sampler.
 *
 * @subsection binding_model_samplers Textures and samplers
 *
 * Textures and samplers are bound separately, never as combined
 * image-samplers, because neither D3D12 nor Metal has a combined object.
 * A @c texture slot at binding @c b owns two shader bindings: the sampled
 * image at @c b and its sampler at @ref sampler_binding (@c b) =
 * @c b + @ref sampler_binding_offset. The shader declares both and
 * combines them at the point of use (HLSL @c tex.Sample(smp, uv)), and a
 * layout declares only the @c texture entry: the sampler binding comes
 * with it. The sampler written there is the standalone sampler the bind
 * group gives at the same binding number (a @c sampler entry, for state
 * a texture cannot carry, such as depth comparison), or else the
 * texture's own sampling state (@c texture_descriptor). Either way it is
 * a shared object from the backend's sampler cache (sampler_cache.hpp),
 * so the number of native samplers follows the number of distinct
 * sampling states, not the number of textures.
 *
 * A @c texture entry without its own sampler
 * (@ref bind_group_layout_entry::own_sampler off) owns only the image
 * binding: the shader reads it through the sampler of another texture
 * slot, and no backend gives it a sampler binding, so several textures
 * can share one against a stage's sampler limit. A shader that declares a
 * sampler at its sampler binding fails the pipeline's binding check.
 *
 * @subsection binding_model_constants Per-frame constants
 *
 * Constants a frame writes once and reads in that frame (a view block,
 * the lights, a pass's parameters) live in slices of the device's upload
 * buffer (@c device::allocate_upload, gpu/upload_ring.hpp), not in a
 * buffer of their own: the slot is a dynamic uniform buffer over
 * @c device::upload_buffer with the block's size, and every
 * @c set_bind_group passes the slice's offset. One bind group then serves
 * every frame, and every draw or pass that binds a different block of
 * the same shape (a shadow cascade, a cube face).
 *
 * @subsection binding_model_bindless The bindless tier
 *
 * A device with @c device_features::bindless also keeps every sampled
 * texture and every sampler in device-wide tables that a shader indexes
 * by number, through one bind group at group 3 (gpu/bindless.hpp). A
 * pipeline that uses the tier has groups 0 .. 2 for its own bind groups.
 *
 * @subsection binding_model_backends Backend mapping
 *
 *   - **Vulkan.** A bind group is a descriptor set and its layout a
 *     descriptor-set layout; the group index is the set number. Uniform
 *     buffers are @c UNIFORM_BUFFER (@c UNIFORM_BUFFER_DYNAMIC with a
 *     dynamic offset) descriptors, storage buffers @c STORAGE_BUFFER,
 *     textures @c SAMPLED_IMAGE at @c b plus @c SAMPLER at
 *     @c sampler_binding(b), storage textures @c STORAGE_IMAGE,
 *     acceleration structures @c ACCELERATION_STRUCTURE_KHR. Push
 *     constants are a @c VkPushConstantRange.
 *   - **D3D12.** A bind group is a pair of descriptor tables in the root
 *     signature: one CBV/SRV/UAV table (uniform buffers as CBVs at
 *     @c b(N), textures as SRVs at @c t(N), storage textures as UAVs at
 *     @c u(N)) and one sampler table (@c s(N)), with the group index as
 *     the register space. A dynamic uniform buffer is a root CBV whose
 *     GPU address moves per bind, and a storage buffer a root SRV at
 *     @c t(N) or root UAV at @c u(N), as the shader declares it, bound
 *     by its address, so its offset need not be a multiple of its
 *     element size. The push-constant block is root constants. The
 *     sampler-binding offset is the one DXC applies with
 *     @c -fvk-s-shift when it compiles HLSL to SPIR-V, so one numbering
 *     serves both.
 *   - **Metal.** A bind group is an argument buffer at the buffer index
 *     of its group, with textures, samplers and buffer addresses as its
 *     members; a dynamic offset is applied with @c setBufferOffset on the
 *     argument buffer's buffers, and the push-constant block is
 *     @c setBytes.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /// @brief The most bind groups a pipeline may use: indices 0 .. 3.
    constexpr uint32_t max_bind_groups = 4;

    /// @brief The distance from a @c texture slot's binding number to its
    ///        sampler's (see @ref binding_model_samplers): bindings 0 .. 63
    ///        for the slots, 64 .. 127 for their samplers. Every backend maps
    ///        a binding to a member, register or descriptor by its number
    ///        alone, with no table sized by the range.
    constexpr uint32_t sampler_binding_offset = 64;

    /// @brief Every binding number a layout declares is below this, so a
    ///        sampler binding never collides with another slot.
    constexpr uint32_t max_binding_number = sampler_binding_offset;

    /// @brief The shader binding of the sampler a @c texture slot at
    ///        @p texture_binding is read through.
    constexpr uint32_t sampler_binding(uint32_t texture_binding)
    {
        return texture_binding + sampler_binding_offset;
    }

    // What a single binding entry stores.
    enum class binding_kind
    {
        uniform_buffer,
        texture,
        sampler,
        storage_buffer,
        storage_texture,
        acceleration_structure,
    };

    // One slot in a layout. The binding number maps directly onto
    // the SPIR-V @c Binding decoration.
    struct bind_group_layout_entry
    {
        uint32_t binding{0};
        binding_kind kind{binding_kind::uniform_buffer};

        // For @c storage_texture only: the image format, matched
        // against the SPIR-V image @c Format decoration. Ignored for
        // other kinds.
        texture_format storage_format{texture_format::rgba8_unorm};

        // For @c storage_texture only: shader-side access mode.
        // Ignored for other kinds.
        storage_access storage_access_mode{storage_access::read_write};

        // For @c texture only: the sampler dimensionality the shader
        // declares (e.g. @c samplerCube vs @c sampler2D). The backend
        // uses it to pick a matching placeholder when a bind group
        // leaves this slot unset. Defaults to 2D.
        texture_dimension dimension{texture_dimension::d2};

        // The shader stages that read this binding. The Vulkan backend
        // bakes it into the descriptor-set layout's @c stageFlags, so a
        // layout must name every stage that declares the binding: the
        // default covers the vertex + fragment pair of a rasterisation
        // pipeline, a compute layout sets @c shader_stages_compute, and
        // a geometry / tessellation consumer widens it.
        shader_stages stages{shader_stages_default};

        // For @c uniform_buffer only: the slot takes a dynamic offset at
        // bind time, added to the bound range's @c offset (see
        // @c render_pass_encoder::set_bind_group). A bind group over such
        // a layout is written once and rebound per draw with a different
        // offset instead of being rebuilt. The value bound here must give
        // an explicit @c binding_value::size — the range each draw reads —
        // and every dynamic offset must be a multiple of
        // @c device_limits::uniform_buffer_offset_alignment. Two layouts
        // are only interchangeable when they agree on this flag. Ignored
        // for other kinds.
        bool has_dynamic_offset{false};

        // For @c texture only: whether the slot brings a sampler binding
        // of its own, at @ref sampler_binding (@c binding). Off, it has
        // none on any backend, and the shader reads the texture through
        // another texture slot's sampler (see @ref binding_model_samplers);
        // the slot then counts for no sampler against a stage's limit.
        // Ignored for other kinds.
        bool own_sampler{true};
    };

    /// @brief Whether @p entry has a sampler binding: a @c texture slot with its own sampler.
    constexpr bool has_sampler_binding(const bind_group_layout_entry& entry)
    {
        return entry.kind == binding_kind::texture && entry.own_sampler;
    }

    struct bind_group_layout_descriptor
    {
        std::vector<bind_group_layout_entry> entries;
    };

    /**
     * @brief The sampler bindings @p layout holds, one per texture slot with
     *        its own sampler: what it counts against a stage's sampler limit
     *        (16 on Direct3D 12's resource binding tier 1, and Vulkan's least
     *        @c maxPerStageDescriptorSamplers).
     */
    inline uint32_t sampler_binding_count(const bind_group_layout_descriptor& layout)
    {
        uint32_t count = 0;
        for (const bind_group_layout_entry& entry : layout.entries)
        {
            count += has_sampler_binding(entry) ? 1u : 0u;
        }
        return count;
    }

    // A concrete value for one binding slot. Only the field matching
    // @ref kind is read. The non-active fields are present to keep
    // the type a plain aggregate so call sites can use designated
    // initializers without juggling a tagged union.
    struct binding_value
    {
        uint32_t binding{0};
        binding_kind kind{binding_kind::uniform_buffer};

        gpu::buffer buffer_value{};
        gpu::texture texture_value{};
        gpu::sampler sampler_value{};
        // For @c acceleration_structure only: the top-level structure.
        gpu::acceleration_structure acceleration_structure_value{};

        // For @c storage_texture only: the mip level to bind as the
        // image. Cube and 3D storage images bind every layer (the IBL
        // compute writes a whole cube level through an @c imageCube), so
        // only the level needs selecting. Ignored for other kinds and
        // defaults to the base level.
        uint32_t storage_level{0};

        // For @c uniform_buffer / @c storage_buffer only: the byte range
        // of @ref buffer_value the slot exposes. @c offset must be a
        // multiple of the matching @c device_limits offset alignment; a
        // @c size of 0 covers the rest of the buffer from @c offset. The
        // defaults bind the whole buffer. A dynamic slot (see
        // @ref bind_group_layout_entry::has_dynamic_offset) needs a
        // non-zero @c size: each bind adds its dynamic offset to
        // @c offset and exposes @c size bytes from there.
        size_t offset{0};
        size_t size{0};
    };

    struct bind_group_descriptor
    {
        bind_group_layout layout{};
        std::vector<binding_value> entries;
    };
} // namespace rendering_engine::gpu
