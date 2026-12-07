// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_resources.hpp
 * @brief Vulkan-side record types stored inside the @c vk_device's
 *        handle_pool slots.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/backend/vulkan/vk_allocator.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_pipeline_variants.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/bindless.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    // Most frames the backend can keep in flight; the per-frame rings
    // (sync objects, command pools, swapchain depth images, the copies
    // of a dynamic buffer, a bind group's descriptor sets) are sized by
    // it and the runtime count device::init is given is clamped to it.
    // Equal to gpu::max_frames_in_flight (checked in vk_frame.cpp).
    inline constexpr uint32_t k_max_frames_in_flight = 2;

    struct vk_buffer
    {
        VkBuffer object{VK_NULL_HANDLE};
        // The VMA allocation backing @c object; the buffer and the
        // allocation are created and destroyed as one
        // (vmaCreateBuffer / vmaDestroyBuffer).
        VmaAllocation allocation{VK_NULL_HANDLE};
        // The size the caller asked for: what one copy holds and what
        // every offset is checked against. @c object is
        // @c region_count * @c region_stride bytes long.
        size_t size{0};
        buffer_usage usage{0};
        buffer_usage_hint hint{buffer_usage_hint::static_data};
        // The bytes of the allocation above, counted in memory_stats under
        // the category categorize_buffer gives @c usage.
        uint64_t memory_bytes{0};

        // Persistent map for host-visible buffers (dynamic / stream
        // hint), owned by the allocation and released with it. Null for
        // device-local buffers; those are written through the staging
        // ring in @c vk_device::write_buffer.
        void* mapped{nullptr};

        // A dynamic_data buffer on a device with several frames in
        // flight holds one copy ("region") of its @c size bytes per
        // frame slot, @c region_stride apart (the size rounded up to
        // the uniform / storage offset alignment), so the host writes
        // the current frame's copy while the frames in flight read
        // theirs. Every write lands in the current slot's region; the
        // regions of the other slots fall behind and each records, as
        // one byte span, the union of the writes it has missed
        // (@c gap): before a region is written or bound again the
        // device copies that span across from @c latest_region — the
        // region every write so far has reached — so a buffer written
        // once and one rewritten every frame both read as a single
        // buffer would. A single-region buffer (static, stream, or one
        // frame in flight) has @c region_count 1 and no bookkeeping.
        struct region_gap
        {
            VkDeviceSize begin{0};
            VkDeviceSize end{0};

            bool empty() const noexcept
            {
                return end <= begin;
            }
        };
        uint32_t region_count{1};
        VkDeviceSize region_stride{0};
        uint32_t latest_region{0};
        std::array<region_gap, k_max_frames_in_flight> gaps{};
    };

    struct vk_texture
    {
        VkImage image{VK_NULL_HANDLE};
        // Null for swapchain wrappers (@c external), which the device
        // does not allocate, and for a texture placed in a memory heap.
        VmaAllocation allocation{VK_NULL_HANDLE};
        // The bytes of the allocation above, counted in memory_stats under
        // render targets when @c counted_as_target; zero for no allocation.
        uint64_t memory_bytes{0};
        bool counted_as_target{false};
        // The whole-chain sampling view: every level and layer, the
        // depth aspect only for a depth-stencil format (a sampled view
        // names one aspect).
        VkImageView view{VK_NULL_HANDLE};

        // Single-mip image views used when the texture is bound as a
        // storage image (the @c storage_texture binding kind), indexed
        // by mip level and built lazily in @c create_bind_group. A
        // storage descriptor must reference exactly one mip level, so
        // these are distinct from @c view (the whole-chain sampling
        // view). Released alongside the texture.
        std::vector<VkImageView> storage_views;

        // Single-level, single-layer 2D views a render pass attaches
        // the texture through, indexed @c layer * mip_levels + mip and
        // built lazily by @c vk_device::attachment_image_view. Every
        // aspect of the format, since an attachment writes them all.
        // Released alongside the texture.
        std::vector<VkImageView> attachment_views;

        // The sampler the texture's descriptor asks for (see
        // texture_descriptor), bound when a bind group names no
        // standalone sampler for it. An entry of the device's sampler
        // cache, shared with every texture of the same sampling state;
        // the texture does not own it.
        VkSampler default_sampler{VK_NULL_HANDLE};

        // The texture's slot in the device's bindless texture table
        // (gpu/bindless.hpp): every single-sampled texture that can be
        // sampled has one while the tier is on; released, deferred,
        // when the texture is destroyed.
        bindless_index bindless_slot{invalid_bindless_index};

        // The state the image is in between command buffers (see
        // gpu/resource_state.hpp): sampled for every texture that can be
        // sampled, otherwise the state of its other use. create_texture
        // moves the new image into it and every command buffer that uses
        // the texture returns it there before it ends.
        gpu::resource_state resting{gpu::resource_state::shader_read};
        texture_format format{texture_format::rgba8_unorm};
        // The VkFormat actually backing the image. For depth formats
        // this is what the device's fallback chain resolved at init
        // (see vk_device::vk_format_for), not a fixed translation of
        // @c format, so the aspect is recorded alongside it rather
        // than re-derived from the engine format.
        VkFormat vk_format{VK_FORMAT_R8G8B8A8_UNORM};
        VkImageAspectFlags aspect{VK_IMAGE_ASPECT_COLOR_BIT};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t depth{1};
        uint32_t mip_levels{1};
        // Six for a cube, the descriptor's count for an array, 1
        // otherwise.
        uint32_t array_layers{1};
        // Samples per texel; above 1 the image is a multisampled
        // attachment with a single level and no uploads.
        uint32_t samples{1};
        texture_usage usage{texture_usage_default};
        bool mipmaps{false};
        // The format supports the linear blit generate_mipmaps derives
        // the chain with.
        bool blit_capable{false};
        bool storage{false};
        bool is_depth{false};
        bool is_cube{false};
        bool is_array{false};
        bool is_3d{false};

        // True for swapchain image wrappers; the device does not own
        // the @c VkImage and must not destroy it.
        bool external{false};
    };

    struct vk_sampler
    {
        // An entry of the device's sampler cache, shared by every
        // sampler handle with the same normalized descriptor; the
        // handle does not own it.
        VkSampler object{VK_NULL_HANDLE};
        sampler_descriptor descriptor;
    };

    struct vk_shader_module
    {
        VkShaderModule object{VK_NULL_HANDLE};
        shader_stage stage{shader_stage::vertex};
        // What the module's code binds, which every pipeline built from it
        // is checked against; empty when the code could not be read.
        std::optional<shader_reflection> reflection;
    };

    struct vk_bind_group_layout
    {
        bind_group_layout_descriptor descriptor;
        VkDescriptorSetLayout object{VK_NULL_HANDLE};
    };

    // What compiling a graphics pipeline variant needs besides the
    // formats, resolved on the main thread so a compile job reads no
    // device table: the descriptor, the layout and the shader modules of
    // the vertex, fragment, geometry, tessellation control and
    // tessellation evaluation stages (null where the stage is unused).
    // Shared by the pipeline record and its in-flight compile jobs, and
    // replaced, not changed, when a hot reload swaps a module.
    struct vk_graphics_build_inputs
    {
        pipeline_descriptor descriptor;
        VkPipelineLayout layout{VK_NULL_HANDLE};
        std::array<VkShaderModule, 5> modules{};
    };

    struct vk_pipeline
    {
        VkPipelineLayout layout{VK_NULL_HANDLE};
        bool is_compute{false};

        // Compute pipelines are built up-front in
        // @c create_compute_pipeline, from @c compute_shader (kept so the
        // debug hot reload can rebuild the pipeline when that module's
        // code is replaced).
        VkPipeline compute_object{VK_NULL_HANDLE};
        shader_module compute_shader{};
        // The compute pipeline's bind-group layouts, which a hot reload
        // checks the replaced module against.
        std::vector<bind_group_layout> compute_layouts;

        // A graphics pipeline_descriptor materialises as one VkPipeline
        // per set of attachment formats it is drawn into (the HDR scene
        // target, a depth-only shadow map, the window backbuffer...).
        // The formats are the whole key: front face is dynamic state the
        // encoder sets per target orientation, so nothing about a
        // particular target, its extent or its images reaches the
        // pipeline, and a variant stays valid for the pipeline's life.
        // Variants are compiled ahead of the draw on the job pool (see
        // vk_device::schedule_ahead_compiles) or, for formats nothing
        // named, by the first bind (vk_device::graphics_pipeline_for).
        std::shared_ptr<vk_graphics_variant_table> graphics_variants;
        std::shared_ptr<const vk_graphics_build_inputs> build_inputs;

        // The descriptor the pipeline was created from: the vertex
        // strides and push-constant ranges the encoder checks against.
        // Empty for compute pipelines.
        pipeline_descriptor descriptor;
    };

    struct vk_bind_group
    {
        bind_group_layout layout{};
        // One descriptor set per frame slot when any buffer the group
        // binds is multi-buffered (see vk_buffer::region_count): set
        // @c s points at region @c s of each such buffer, and a bind
        // picks the set of the current frame slot. Otherwise a single
        // set, which every slot binds. The sets are written once, at
        // creation, and never updated.
        std::array<VkDescriptorSet, k_max_frames_in_flight> descriptor_sets{};
        uint32_t set_count{0};
        // The pool of the device's grow-on-demand chain each set was
        // allocated from (the chain may grow between two sets of one
        // group); a set is only ever freed back to its own pool.
        std::array<VkDescriptorPool, k_max_frames_in_flight> pools{};
        std::vector<binding_value> entries;
        // Dynamic uniform-buffer slots of the layout the set was
        // allocated with: how many offsets every bind must pass. Kept
        // here because the layout may be destroyed before the group.
        uint32_t dynamic_count{0};

        // The set to bind for frame slot @p slot; null for a group whose
        // allocation failed or that was destroyed.
        VkDescriptorSet descriptor_set(uint32_t slot) const noexcept
        {
            if (set_count == 0)
            {
                return VK_NULL_HANDLE;
            }
            return descriptor_sets[set_count == 1 ? 0 : slot % set_count];
        }
    };

    // One attachment of an off-screen target: the texture it renders
    // into (allocated by the device and released with the target when
    // @c owned, otherwise imported and left to its owner) and the
    // level / layer it is attached at.
    struct vk_attachment
    {
        texture tex{};
        bool owned{false};
        uint32_t mip_level{0};
        uint32_t layer{0};
    };

    // A render target: the attachments a dynamic-rendering instance
    // begun on it renders into. Off-screen attachments are reached
    // through single-level, single-layer views their textures cache
    // (@c vk_texture::attachment_views); the swapchain target's colour
    // attachment is the acquired image and its depth the frame slot's
    // depth image, both owned by @c vk_swapchain.
    struct vk_render_target
    {
        uint32_t width{0};
        uint32_t height{0};
        uint32_t samples{1};
        bool has_depth{true};
        // The depth attachment's format carries a stencil plane (or
        // the swapchain depth does), so it clears and stores with it.
        bool has_stencil{false};

        // Colour attachments in location order, empty for the
        // swapchain (whose one colour plane is the acquired image) and
        // for a depth-only target. Exposed for next-pass sampling
        // through @c render_target_color_texture.
        std::vector<vk_attachment> color;
        vk_attachment depth;

        bool is_swapchain{false};
    };

    // A pool of timestamp queries.
    // A block of device memory textures are placed in (texture_descriptor::heap).
    struct vk_memory_heap
    {
        VmaAllocation allocation{VK_NULL_HANDLE};
        uint64_t size{0};
    };

    struct vk_query_set
    {
        VkQueryPool pool{VK_NULL_HANDLE};
        uint32_t count{0};
    };

    // A buffer an acceleration structure owns outright (its storage, its
    // scratch, a top-level structure's instances), outside the buffer
    // table: no handle names it and nothing but the structure uses it.
    struct vk_owned_buffer
    {
        VkBuffer object{VK_NULL_HANDLE};
        VmaAllocation allocation{VK_NULL_HANDLE};
        VkDeviceAddress address{0};
        VkDeviceSize size{0};
        // Persistently mapped, for the instances; null otherwise.
        void* mapped{nullptr};
    };

    struct vk_acceleration_structure
    {
        VkAccelerationStructureKHR object{VK_NULL_HANDLE};
        // What a top-level structure's instances name a bottom-level one
        // by.
        VkDeviceAddress address{0};
        // The descriptor it was created from: a bottom-level build reads
        // its geometry, a top-level one its capacity, and both its flags.
        acceleration_structure_descriptor descriptor;
        vk_owned_buffer storage;
        // Sized for the larger of a build and an update; none for a
        // compacted structure that cannot be updated.
        vk_owned_buffer scratch;
        // A top-level structure's instances, one region of
        // max_instances records per frame slot, so a build this frame
        // never overwrites what a frame in flight reads.
        vk_owned_buffer instances;
        VkDeviceSize instance_region_stride{0};
        // The instance count of the last top-level build, which an
        // update must keep.
        uint32_t built_instances{0};
        bool built{false};
        // With acceleration_structure_allow_compaction: the query the
        // build writes the compacted size into, whether a build wrote it,
        // and the size once read back.
        VkQueryPool compaction_query{VK_NULL_HANDLE};
        bool compaction_written{false};
        uint64_t compacted_size{0};
    };
} // namespace rendering_engine::gpu::backend::vulkan
