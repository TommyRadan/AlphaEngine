// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device.hpp
 * @brief Vulkan implementation of @ref gpu::device.
 *
 * @c vk_device is a facade over the backend's components, one header
 * each: vk_instance (the instance, the debug messenger and the
 * surface), vk_physical_device and vk_logical_device (GPU selection,
 * feature and format negotiation, the queues, the memory allocator and
 * device loss), vk_pipeline_cache, vk_transfer (the transfer batches
 * and the staging ring), vk_frame (the frames in flight, the timeline
 * semaphore that tracks them, their command pools and submissions, the
 * deferred-destroy queue), vk_descriptor_allocator
 * (the descriptor pool chain), vk_query_pool (timestamp queries),
 * and vk_swapchain. It owns them as members,
 * declared in bring-up order; init brings them up and quit shuts them
 * down explicitly, step by step, and no component releases anything
 * in its destructor. vk_device.cpp holds that lifecycle and the frame
 * boundary, submission and swapchain rebuild that order the
 * components' work. The resource tables (vk_resources.hpp) stay
 * vk_device members, with a translation unit per resource family
 * (vk_device_buffer.cpp, vk_device_texture.cpp, vk_device_bind_group.cpp,
 * vk_device_pipeline.cpp, vk_device_shader.cpp,
 * vk_device_render_target.cpp), one for the tables as a whole
 * (vk_device_resources.cpp) and one for the resource states every
 * barrier comes from (vk_device_states.cpp, over vk_barriers.hpp).
 *
 * The backend keeps up to k_max_frames_in_flight frames in flight
 * (rendering_engine::graphics_settings::frames_in_flight, 2 by default): each
 * frame records into its own slot — an image-available semaphore, a
 * command pool and a swapchain depth image — and
 * begin_frame waits only for the frame that last used the slot, so the
 * CPU records frame N+1 while the GPU draws frame N. Everything the
 * host rewrites is kept apart per slot: a dynamic_data buffer holds one
 * copy per slot and a bind group over one holds one descriptor set per
 * slot (see vk_buffer::region_count), so no host write ever lands in
 * memory a frame in flight reads. Resources are destroyed through a
 * queue gated on the queue submission that could last have referenced
 * them (see enqueue_destroy). Barriers come from a
 * gpu::resource_state_tracker per command buffer: every texture and
 * buffer rests in one state between command buffers (a sampled texture
 * in the sampled layout, a swapchain image in the presentation layout),
 * and a render pass, a compute binding, a copy or the end of the
 * command buffer moves it on with the minimal barrier. Every render
 * pass is a dynamic-rendering instance (vkCmdBeginRendering) over the
 * target's attachment views: there is no VkRenderPass or VkFramebuffer,
 * and a graphics pipeline is compiled against attachment formats
 * alone. Shaders arrive as SPIR-V from
 * @ref gpu::compile_library_shader.
 * Recording is single-threaded except inside a render pass begun with
 * render_pass_descriptor::parallel: its draws go into secondary
 * command buffers, one per recording lane (acquire_secondary_command_
 * buffer: a command pool per lane and frame slot, reset with the
 * frame's primary pool), which the job pool's workers record at once
 * while the main thread waits, and the primary then executes in order.
 * The two device paths a worker can reach that change state — the
 * per-format VkPipeline variants (graphics_pipeline_for, read without a
 * lock once compiled, compiled under a lock per variant otherwise) and
 * the multi-buffered region sync a bind performs
 * (ensure_host_region_current, under a mutex) — synchronise
 * themselves; every other lookup is a read of state
 * the main thread leaves alone for the duration of the fork. Device
 * memory comes from the
 * Vulkan Memory Allocator (vk_allocator.hpp): every buffer and image is
 * a sub-allocation of VMA's memory blocks rather than its own
 * vkAllocateMemory, and host-visible buffers are persistently mapped
 * by their allocation. Uploads go through one persistently mapped
 * staging ring and a batched transfer command buffer that is submitted
 * with its own fence ahead of the frame (see vk_transfer.hpp). Compute
 * pipelines and storage-image bind groups are implemented (the IBL
 * convolution runs on the GPU), as are indirect draws,
 * memory barriers, the buffer <-> texture copies, timestamp queries
 * and the VK_EXT_debug_utils labels.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/backend/handle_pool.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_allocator.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_check.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_descriptor_allocator.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_frame.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_instance.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_logical_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_physical_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_pipeline_cache.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_query_pool.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_resources.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_swapchain.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_transfer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/frame_pacing.hpp>
#include <rendering_engine/gpu/sampler_cache.hpp>
#include <rendering_engine/gpu/upload_ring.hpp>
#include <rendering_engine/gpu/vertex_input.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    // The optional core features the backend asks for are requested
    // only when vkGetPhysicalDeviceFeatures reports them, and the
    // grants land in the base class's device_features (see
    // gpu::device::features): a feature is requested only when the
    // physical device reports it, and what is missing is logged once
    // at warning level. Consumers gate on the grants rather than
    // assuming: a wireframe material draws line lists over its draws'
    // edges without fill_mode_non_solid (wireframe_edges.hpp) and a
    // point material fills its polygons, multi-draw indirect is unrolled
    // into single draws without multi_draw_indirect, and a pipeline
    // that attaches a stage whose feature is missing is refused.
    struct vk_device : public device
    {
        vk_device();
        ~vk_device() override;

        void init(const surface_desc& surface, uint32_t frames_in_flight) override;
        void quit() override;

        texture_usage format_support(texture_format format) const override;

        buffer create_buffer(const buffer_descriptor& descriptor) override;
        texture create_texture(const texture_descriptor& descriptor) override;
        texture_memory_requirements texture_memory(const texture_descriptor& descriptor) override;
        memory_heap create_memory_heap(const memory_heap_descriptor& descriptor) override;
        memory_usage memory_stats() const override;
        void set_texture_anisotropy(float level) override;
        float texture_anisotropy() const noexcept override
        {
            return m_texture_anisotropy;
        }
        sampler create_sampler(const sampler_descriptor& descriptor) override;
        shader_module create_shader_module(const shader_module_descriptor& descriptor) override;
        bind_group_layout create_bind_group_layout(const bind_group_layout_descriptor& descriptor) override;
        pipeline create_pipeline(const pipeline_descriptor& descriptor) override;
        pipeline create_compute_pipeline(const compute_pipeline_descriptor& descriptor) override;
        void prewarm_attachment_formats(const attachment_formats& formats) override;
        void set_pipeline_compile_jobs(core::job_pool* jobs) override;
        pipeline_compile_stats compile_stats() const override;
        bind_group create_bind_group(const bind_group_descriptor& descriptor) override;
        query_set create_query_set(const query_set_descriptor& descriptor) override;

        void destroy(buffer handle) override;
        void destroy(texture handle) override;
        void destroy(sampler handle) override;
        void destroy(shader_module handle) override;
        void destroy(bind_group_layout handle) override;
        void destroy(pipeline handle) override;
        void destroy(bind_group handle) override;
        void destroy(query_set handle) override;
        void destroy(memory_heap handle) override;
        void destroy(acceleration_structure handle) override;

        // Acceleration structures (vk_device_acceleration_structure.cpp).
        acceleration_structure
        create_acceleration_structure(const acceleration_structure_descriptor& descriptor) override;
        uint64_t acceleration_structure_compacted_size(acceleration_structure source) override;
        acceleration_structure create_compacted_acceleration_structure(acceleration_structure source) override;

        void set_debug_name(buffer handle, const char* name) override;
        void set_debug_name(texture handle, const char* name) override;
        void set_debug_name(sampler handle, const char* name) override;
        void set_debug_name(pipeline handle, const char* name) override;
        void set_debug_name(render_target handle, const char* name) override;

        void write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset) override;
        bool read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset) override;
        upload_allocation allocate_upload(size_t size) override;
        buffer upload_buffer() const noexcept override;

        bind_group_layout bindless_bind_group_layout() const noexcept override;
        bind_group bindless_bind_group() const noexcept override;
        texture placeholder_texture(texture_dimension dimension) const noexcept override;
        bindless_index texture_bindless_index(texture texture_handle) const override;
        bindless_index texture_sampler_bindless_index(texture texture_handle) const override;
        bindless_index sampler_bindless_index(sampler sampler_handle) const override;
        void write_texture(texture texture_handle, const void* data, size_t size) override;
        bool write_texture_region(texture texture_handle,
                                  const texture_write_region& region,
                                  const void* data,
                                  size_t size) override;
        bool read_texture(texture texture_handle, const texture_copy_region& region, void* out, size_t size) override;
        void write_texture_3d(texture texture_handle, const void* data, size_t size) override;
        void write_cube_face(texture texture_handle, cube_face face, const void* data, size_t size) override;
        void generate_mipmaps(texture texture_handle) override;

        render_target swapchain_target() override;
        // Window-size hint. A size that matches the live swapchain is
        // a no-op; 0x0 suspends presentation (minimised); anything
        // else rebuilds the swapchain against the surface's *current*
        // capabilities — the surface, not the hint, decides the
        // extent (see recreate_swapchain).
        void resize_swapchain(uint32_t width, uint32_t height) override;
        bool swapchain_suspended() const noexcept override;
        bool swapchain_encodes_srgb() const noexcept override;
        display_encoding active_display_encoding() const override;
        display_capabilities query_display_capabilities() const override;
        render_target create_render_target(const render_target_descriptor& descriptor) override;
        void destroy(render_target handle) override;
        texture render_target_color_texture(render_target handle, uint32_t index = 0) override;
        texture render_target_depth_texture(render_target handle) override;

        bool resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks) override;

        std::unique_ptr<command_encoder> create_command_encoder() override;
        // Queue the encoder's command buffer, after flushing the open
        // transfer batch ahead of it so every upload recorded so far
        // lands first in queue order. Inside a frame the buffer is one
        // of the frame's submissions (see vk_frame::submit): the first
        // that renders into the acquired swapchain image waits its
        // image-available semaphore, and the frame's last, which
        // end_frame queues, signals the image's render-finished
        // semaphore and the frame's serial on the timeline. Outside a
        // frame the work is queued at once on a serial of its own — no
        // binary semaphores, no present, no idle wait — and the next
        // begin_frame of the current slot waits for it like a frame.
        void submit(std::unique_ptr<command_encoder> encoder) override;
        std::unique_ptr<command_encoder> create_async_compute_encoder() override;
        uint64_t submit_async(std::unique_ptr<command_encoder> encoder) override;
        void wait_async(uint64_t value) override;

        // Frame boundary. begin_frame waits on the timeline for the
        // frame that last recorded into the frame's slot,
        // frames_in_flight() frames ago, reclaims every transfer batch
        // that has completed, resets the slot's command pool and drains
        // the deferred destroys whose submission has retired, so every
        // host write the renderer makes afterwards lands in memory the
        // GPU is done with. It does not acquire an image; while the
        // swapchain is suspended it polls the surface and rebuilds as
        // soon as the extent is usable again. end_frame queues the
        // frame's last submission, presents the image acquired this
        // frame (when that submission signalled its render-finished
        // semaphore), rebuilds the swapchain if the present reported it out of
        // date or suboptimal, and advances to the next slot.
        void begin_frame() override;
        void end_frame() override;
        bool present_intermediate() override;

        // A command encoder began drawing into the swapchain (@p delta 1),
        // or one that did was submitted or dropped (-1): a present inside
        // the frame requires every such encoder submitted first.
        void note_swapchain_encoder(int delta) noexcept
        {
            m_swapchain_encoders += delta;
        }

        // Dear ImGui's Vulkan renderer backend behind the overlay
        // interface, drawing into the debug pass's swapchain render
        // pass (vk_overlay_renderer.cpp); null in a build without ImGui.
        std::unique_ptr<overlay_renderer> create_overlay_renderer() override;

        // The slot ring: see gpu::device. The count init was given,
        // clamped to k_max_frames_in_flight.
        uint32_t frames_in_flight() const noexcept override;
        uint32_t frame_slot() const noexcept override;

#if defined(ALPHAENGINE_TOOLS)
        // Tools-build hot reload (see gpu::device). The new VkShaderModules are
        // created first, then every pipeline built from a replaced module
        // is rebuilt against them — the compute object, and each graphics
        // variant for the render pass, orientation and attachments it was
        // built for — before anything is installed, so a failure puts the
        // old modules back and leaves every pipeline as it was. The old
        // modules and pipeline objects go through enqueue_destroy.
        bool reload_shader_modules(const std::vector<shader_module_update>& updates) override;
        bool shader_module_live(shader_module module) override;
#endif

        // Internal accessors used by the encoder to map handles
        // back to records.
        vk_buffer* lookup_buffer(buffer h);
        vk_texture* lookup_texture(texture h);
        vk_sampler* lookup_sampler(sampler h);
        vk_shader_module* lookup_shader_module(shader_module h);
        vk_pipeline* lookup_pipeline(pipeline h);
        vk_bind_group* lookup_bind_group(bind_group h);
        vk_render_target* lookup_render_target(render_target h);
        vk_bind_group_layout* lookup_bind_group_layout(bind_group_layout h);
        vk_query_set* lookup_query_set(query_set h);

        // Vulkan handles + helpers exposed to per-resource TUs.
        VkInstance instance() const noexcept;
        VkDevice vk_handle() const noexcept;
        VkPhysicalDevice physical_device() const noexcept;
        VkQueue graphics_queue() const noexcept;
        uint32_t graphics_queue_family() const noexcept;
        // The memory allocator every buffer and image is allocated
        // from; alive from create_logical_device until quit.
        VmaAllocator allocator() const noexcept;
        // The pipeline cache every graphics and compute pipeline is
        // created through — the backend's own and the Dear ImGui
        // backend's. Seeded at init from the file the previous run
        // wrote (see vk_pipeline_cache.hpp) and written back at quit;
        // VK_NULL_HANDLE when the shader cache is disabled or the cache
        // could not be created, which every vkCreate*Pipelines call
        // accepts.
        VkPipelineCache pipeline_cache() const noexcept;
        // True once a queue operation reported VK_ERROR_DEVICE_LOST.
        // From then on every submit, acquire and present is a no-op
        // and the next end_frame throws, once, so the main loop's
        // failure path tears the engine down in order rather than
        // looping on a dead device. See
        // vk_logical_device::mark_device_lost.
        bool device_lost() const noexcept;
        // The VkFormat backing @p format on this device. Depth formats
        // come from the fallback chains resolved once at init
        // (resolve_depth_formats, see vk_negotiate.hpp); colour formats
        // are the fixed translation. Both the swapchain depth buffer
        // and create_texture go through here so a target and the
        // textures sampled from it agree on the format.
        VkFormat vk_format_for(texture_format format) const noexcept;
        // Number of images the swapchain was created with — surfaced so
        // the Dear ImGui Vulkan backend can size its frame resources.
        uint32_t swapchain_image_count() const noexcept;
        // Counter bumped on every successful swapchain (re)build: 1 after
        // the first build, one more after each rebuild. The swapchain
        // log line reports it.
        uint64_t swapchain_generation() const noexcept;
        uint32_t current_swapchain_image_index() const noexcept;
        bool have_current_swapchain_image() const noexcept;
        // The view of swapchain image @p image_index a render pass on
        // the swapchain target renders into, and the current frame
        // slot's depth view (one per slot, so two frames in flight never
        // share a depth buffer).
        VkImageView swapchain_image_view(uint32_t image_index) const noexcept;
        VkImageView swapchain_depth_view() const noexcept;
        // vkCmdBindVertexBuffers2 (core 1.3): every graphics pipeline
        // declares its vertex strides dynamic, so materials declared
        // with @c vertex_layout.stride==0 (the engine's shorthand for
        // "stride supplied per draw") get the real stride at bind time.
        PFN_vkCmdBindVertexBuffers2 cmd_bind_vertex_buffers2() const noexcept;
        // VK_EXT_mesh_shader's draws; null without mesh shaders.
        PFN_vkCmdDrawMeshTasksEXT cmd_draw_mesh_tasks() const noexcept;
        PFN_vkCmdDrawMeshTasksIndirectEXT cmd_draw_mesh_tasks_indirect() const noexcept;
        PFN_vkCmdDrawMeshTasksIndirectCountEXT cmd_draw_mesh_tasks_indirect_count() const noexcept;
        // VK_KHR_fragment_shading_rate's dynamic rate; null without
        // variable-rate shading.
        PFN_vkCmdSetFragmentShadingRateKHR cmd_set_fragment_shading_rate() const noexcept;
        // The VK_EXT_debug_utils label entry points, null when the
        // extension was not enabled (the encoder then records no
        // labels).
        PFN_vkCmdBeginDebugUtilsLabelEXT cmd_begin_debug_label() const noexcept;
        PFN_vkCmdEndDebugUtilsLabelEXT cmd_end_debug_label() const noexcept;
        // vkCmdPipelineBarrier2 (synchronization2, core 1.3).
        PFN_vkCmdPipelineBarrier2 cmd_pipeline_barrier2() const noexcept;

        // The attachment formats a render pass on @p target renders
        // into, with the depth attachment only when @p use_depth and the
        // target has one: what a pipeline bound in the pass is compiled
        // against and what its secondaries inherit.
        vk_rendering_formats rendering_formats(const vk_render_target& target, bool use_depth) noexcept;

        // Lazily create (and cache on the texture) the single-level,
        // single-layer 2D view a render pass attaches @p tex through at
        // @p mip / @p layer, carrying every aspect of the format.
        // Returns VK_NULL_HANDLE when the subresource is out of range or
        // the view cannot be created.
        VkImageView attachment_image_view(vk_texture& tex, uint32_t mip, uint32_t layer);

        // The @c VkPipeline for @p handle compiled against the
        // attachment formats @p formats. The engine creates pipelines
        // once but binds them in passes with different attachments (the
        // HDR scene target, a shadow map, the swapchain), so each
        // pipeline_descriptor materialises into one VkPipeline per set
        // of formats it draws into. The variants are owned by the
        // pipeline record and torn down with it; nothing about a target
        // but its formats is in the key, so a variant is never stale.
        // One compiled ahead is returned without a lock; one still
        // pending, or one no pipeline or pre-warm entry named, is
        // compiled here, on the recording thread, and counted in
        // compile_stats.
        VkPipeline graphics_pipeline_for(pipeline handle, const vk_rendering_formats& formats);

        // Compile every pipeline variant whose compile job has not run
        // yet, on this thread (the main thread, outside any recording):
        // before a hot reload swaps modules, before the job pool goes,
        // and before a shader module a pending compile reads is
        // destroyed.
        void finish_pending_compiles();

        // -- Resource states ------------------------------------------------
        //
        // Every barrier on a texture or buffer comes from a
        // gpu::resource_state_tracker (gpu/resource_state.hpp): a
        // command encoder keeps one for its command buffer, an upload
        // or a readback one for its copy. Textures are keyed by their
        // handle id, buffers by theirs, and the swapchain's images and
        // depth buffers, which have no handle, by the tagged keys below.

        // The tracker's description of @p tex: its levels and layers,
        // starting and resting in its resting state.
        static gpu::texture_track_desc track_desc(const vk_texture& tex) noexcept;
        static uint64_t swapchain_image_key(uint32_t index) noexcept;
        static uint64_t swapchain_depth_key(uint32_t slot) noexcept;
        // Issue the transitions @p states recorded since it was last
        // taken into @p cmd, as synchronization2 barriers.
        void record_transitions(VkCommandBuffer cmd, gpu::resource_state_tracker& states);
        // Before a render pass opens on @p target: return everything
        // @p states moved out of its resting state (the attachments of
        // the previous pass, the images a compute pass wrote) to it,
        // move the pass's attachments into their attachment states —
        // discarding the contents of those the pass does not load — and
        // issue the barriers. A swapchain target uses the acquired
        // image and the current slot's depth buffer.
        void transition_render_pass_attachments(VkCommandBuffer cmd,
                                                gpu::resource_state_tracker& states,
                                                const vk_render_target& target,
                                                const render_pass_descriptor& descriptor,
                                                bool use_depth,
                                                bool use_shading_rate_image);
        // Before a dispatch reads @p group: move the textures and
        // buffers it binds into the states a compute shader uses them
        // in (a storage image's bound level to storage, a sampled
        // texture to shader read, a storage buffer to storage) and
        // issue the barriers.
        void transition_compute_bindings(VkCommandBuffer cmd,
                                         gpu::resource_state_tracker& states,
                                         const vk_bind_group& group);

        // Record into @p cmd a build or refit of the bottom-level
        // structure @p target from its geometry, between barriers that
        // order it after every earlier write and before every later
        // read (vk_device_acceleration_structure.cpp).
        void record_bottom_level_build(VkCommandBuffer cmd,
                                       acceleration_structure target,
                                       acceleration_structure_build_mode mode);
        // The same for the top-level structure @p target over
        // @p instances, written into the current frame slot's region of
        // its instance buffer.
        void record_top_level_build(VkCommandBuffer cmd,
                                    acceleration_structure target,
                                    std::span<const acceleration_structure_instance> instances,
                                    acceleration_structure_build_mode mode);
        // Record the compacting copy of @p source into @p target.
        void record_acceleration_structure_compaction(VkCommandBuffer cmd,
                                                      acceleration_structure target,
                                                      acceleration_structure source);

        // Acquire the next swapchain image for the current frame, once
        // per frame, when the first swapchain-targeted pass opens (see
        // vk_swapchain::acquire_swapchain_image). Because an
        // out-of-date acquire rebuilds the swapchain and so replaces the
        // swapchain target's images and extent, callers read nothing
        // from that target until this returns.
        void acquire_swapchain_image();

        // A primary command buffer for a command encoder, from the
        // current frame's pool (see vk_frame).
        VkCommandBuffer acquire_frame_command_buffer();
        // A command buffer for the async compute queue (see
        // vk_frame::acquire_compute_command_buffer).
        VkCommandBuffer acquire_compute_command_buffer();
        // Whether @p states records for a queue without graphics, whose
        // barriers keep to its stages (vk_barriers' compute_queue_sync).
        bool records_for_compute_only_queue(const gpu::resource_state_tracker& states) const noexcept;

        // -- Multi-buffered host-visible buffers ---------------------------
        //
        // See vk_buffer::region_count. A dynamic_data buffer's writes and
        // binds all go to the current frame slot's region; these bring a
        // region up to date before the GPU or the host touches it.

        // Byte offset of the current frame slot's region within
        // @p record's VkBuffer: what every bind and copy adds to the
        // caller's offset. 0 for a single-region buffer.
        VkDeviceSize host_region_offset(const vk_buffer& record) const noexcept;

        // Copy across whatever the current slot's region of @p record
        // has missed since it was last written, so a bind of it reads
        // the buffer's latest contents. Called by the encoder for every
        // buffer it binds or copies from; a no-op for a single-region
        // buffer or a region that is up to date. Outside a frame the
        // frame that last used the slot is waited for first, since it
        // may still be reading the region.
        void ensure_host_region_current(vk_buffer& record);

        // ensure_host_region_current for every buffer @p group binds.
        void prepare_bind_group(vk_bind_group& group);

        // Lazily create (and cache on the texture) the single-mip image
        // view used to bind @p tex as a storage image at @p level. Cube,
        // array and 3D textures bind every layer through one view; the
        // level selects the subresource. Returns VK_NULL_HANDLE if the
        // level is out of range or the view cannot be created.
        VkImageView storage_image_view(vk_texture& tex, uint32_t level);

        // The frame's draw counters (see vk_frame::note_draw).
        void note_render_pass_opened(bool is_swapchain, bool use_depth);
        void note_draw(uint32_t vertex_count);
        void note_draw_indexed(uint32_t index_count);
        void note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices);

        // A secondary command buffer for a parallel render pass's chunk,
        // from recording lane @p lane (see vk_frame).
        VkCommandBuffer acquire_secondary_command_buffer(uint32_t lane);

        // Queue @p fn, which destroys a Vulkan object, to run once no
        // queue submission or transfer batch can still reference it
        // (see vk_frame::enqueue_destroy).
        void enqueue_destroy(std::function<void()> fn);

        // Wait the queue idle and flush every deferred destroy right
        // away, including one stamped for a submission that has not
        // happened yet: once idle, nothing can still reference it,
        // exactly as @c quit reasons about its own final drain. For a
        // caller that manages Vulkan objects of its own outside this
        // device (through @c enqueue_destroy, as the ImGui Vulkan
        // backend's descriptor-set cache does) and must reclaim every
        // one of them before tearing its own state down — ahead of
        // @c quit draining the same queue, by which point that state is
        // already gone. A no-op once the device is lost or was never
        // brought up.
        void flush_pending_destroys();

        // 1x1 placeholder textures (one 2D, one cube) bound in place of
        // an unset sampler slot. Vulkan requires every statically-used
        // descriptor to reference a valid resource, so create_bind_group
        // substitutes the matching-dimension default when a material
        // leaves a texture binding empty. Created in init(), released in
        // quit().
        texture default_texture(texture_dimension dim) const noexcept;

    private:
        // Fills @p record's shape and @p ii from @p descriptor, as
        // create_texture creates it; false (logged) when it cannot be.
        bool describe_texture(const texture_descriptor& descriptor, vk_texture& record, VkImageCreateInfo& ii);

        void create_default_textures();
        // The per-frame upload buffer and its ring (init), and their
        // release (quit, before the resource tables go).
        void create_upload_buffer();
        void destroy_upload_buffer();
        // The bindless tier's descriptor set (vk_device_bindless.cpp):
        // built at init when the device granted descriptor indexing,
        // released at quit after the resource tables.
        void create_bindless_tables();
        void destroy_bindless_tables();
        // Write @p view into a free slot of the texture table and return
        // the slot (invalid without the tier or with a full table).
        bindless_index add_bindless_texture(VkImageView view);
        // Free a texture's slot once the frames that could read it have
        // retired (through the deferred-destroy queue).
        void release_bindless_texture(bindless_index index);
        // Write a sampler the cache just created into a free slot of the
        // sampler table; it keeps the slot for the device's lifetime.
        void add_bindless_sampler(VkSampler sampler);
        // The sampler-table slot of @p sampler, a sampler-cache entry.
        bindless_index bindless_slot_of(VkSampler sampler) const;
        // Release every resource still in a table, then empty the
        // tables (quit, with the device idle and the deferred destroys
        // drained). The query sets are vk_query_pool's.
        void destroy_resource_tables();
        // Fill the base class's device_features / device_limits from
        // the physical device's properties and the grants recorded by
        // create_logical_device.
        void query_capabilities();
        // A compute VkPipeline over @p module and @p layout, through the
        // pipeline cache; VK_NULL_HANDLE (logged) on failure.
        VkPipeline build_compute_pipeline(VkShaderModule module, VkPipelineLayout layout);
        // What the code of @p modules binds checked against @p layouts and
        // the push constants @p ranges give each stage
        // (gpu::check_pipeline_bindings): every mismatch, one per line,
        // or empty when they agree.
        std::string binding_mismatches(const std::vector<bind_group_layout>& layouts,
                                       std::span<const shader_module> modules,
                                       const std::vector<push_constant_range>& ranges) const;
        // The vertex buffers @p descriptor's pipeline declares: its
        // layouts with only the attributes its vertex module's code reads
        // (gpu::select_vertex_input), and the locations that code reads
        // that no layout declares. Every attribute of the layouts when the
        // module's code could not be reflected.
        vertex_input_selection vertex_input_of(const pipeline_descriptor& descriptor) const;

        // -- Ahead-of-draw graphics pipeline compiles
        //    (vk_device_pipeline.cpp) ---------------------------------

        // The descriptor, layout and resolved shader modules of
        // @p record, for its compile jobs.
        std::shared_ptr<const vk_graphics_build_inputs> make_build_inputs(const vk_pipeline& record);
        // The VkFormats @p formats names on this device (the swapchain's
        // own for the backbuffer); false when they cannot be rendered
        // into (a colour format for depth or the reverse, or nothing).
        bool resolve_rendering_formats(const attachment_formats& formats, vk_rendering_formats& out) const;
        // Compile @p variant from @p inputs under its lock unless it is
        // ready; true when this call compiled it. Any thread.
        bool compile_variant(vk_graphics_variant& variant, const vk_graphics_build_inputs& inputs);
        // Add the variant for @p formats to @p record and hand its
        // compile to the job pool (or run it here without one); nothing
        // when the variant exists.
        void schedule_compile(vk_pipeline& record, const attachment_formats& formats);
        // schedule_compile for every set @p record names, or, when it
        // names none, every pre-warm entry it fits.
        void schedule_ahead_compiles(vk_pipeline& record);
        // Retire every variant of @p record: wait out a compile in
        // progress, keep pending jobs from compiling, and hand back the
        // VkPipelines built so far for the caller to destroy.
        std::vector<VkPipeline> cancel_compiles(vk_pipeline& record);
        // The sampler substituted for a texture whose own sampler
        // failed to create, so a null sampler never reaches a sampler
        // descriptor.
        void create_fallback_sampler();
        // The shared VkSampler for @p descriptor from m_sampler_cache,
        // created on the first request for its normalized form (see
        // gpu/sampler_cache.hpp); VK_NULL_HANDLE (logged) when creation
        // fails. Every sampler the device hands out comes from here.
        VkSampler cached_sampler(const sampler_descriptor& descriptor);
        // Destroy every cached VkSampler and log how many requests they
        // served (quit, once nothing can reference them).
        void destroy_sampler_cache();
        // Forced rebuild used by every recovery site: re-queries the
        // surface capabilities (never the cached window size — an
        // OS-driven out-of-date arrives without a resize), waits the
        // device idle and builds a new swapchain at the surface's
        // extent.
        // A 0x0 extent (minimised) or a failed build leaves the device
        // suspended instead of throwing; a later call resumes it.
        // Returns true when a new swapchain is live.
        bool recreate_swapchain();
        // At a frame top: rebuild the swapchain when the requested
        // display encoding changed, and hand an HDR10 swapchain the
        // current metadata once per swapchain and per change.
        void apply_display_output();
        // Bring @p slot's region of @p record up to date except for
        // [@p skip_begin, @p skip_end), which the caller is about to
        // overwrite: copies the rest of the region's gap from the latest
        // region and clears the gap.
        void sync_host_region(vk_buffer& record, uint32_t slot, VkDeviceSize skip_begin, VkDeviceSize skip_end);

        handle_pool<vk_buffer> m_buffers;
        handle_pool<vk_texture> m_textures;
        handle_pool<vk_sampler> m_samplers;
        handle_pool<vk_shader_module> m_shader_modules;
        handle_pool<vk_bind_group_layout> m_bind_group_layouts;
        handle_pool<vk_pipeline> m_pipelines;
        handle_pool<vk_bind_group> m_bind_groups;
        handle_pool<vk_render_target> m_render_targets;
        handle_pool<vk_memory_heap> m_heaps;
        handle_pool<vk_acceleration_structure> m_acceleration_structures;

        // Helpers of vk_device_acceleration_structure.cpp.
        // A buffer of @p size for @p usage (with device addresses), mapped
        // with @p host_visible; false, with nothing allocated, on failure.
        bool create_owned_buffer(vk_owned_buffer& out, VkDeviceSize size, VkBufferUsageFlags usage, bool host_visible);
        // Allocate @p record's structure object, storage of
        // @p storage_size and scratch of @p scratch_size (none for 0), and
        // with compaction its query; false, releasing what was made, on
        // failure.
        bool allocate_acceleration_structure(vk_acceleration_structure& record,
                                             VkDeviceSize storage_size,
                                             VkDeviceSize scratch_size);
        // Hand every object of @p record to the deferred-destroy queue,
        // or with @p now destroy them at once (quit).
        void release_acceleration_structure(vk_acceleration_structure& record, bool now);
        // Destroy every structure left, at quit.
        void destroy_acceleration_structures();
        // The bytes memory_stats reports by category, kept as textures,
        // heaps and buffers come and go; the heap budgets are read from the
        // allocator when memory_stats is called.
        memory_usage m_memory{};
        // The counter of m_memory a buffer created for @p usage is counted in.
        uint64_t& buffer_bytes_of(buffer_usage usage) noexcept;

        // The components, in bring-up order. quit shuts them down
        // explicitly (see quit); their destructors release nothing.
        vk_instance m_instance;
        vk_physical_device m_physical_device;
        vk_logical_device m_device{m_instance, m_physical_device};
        vk_pipeline_cache m_pipeline_cache;
        vk_transfer m_transfer{m_physical_device, m_device};
        vk_frame m_frame{m_physical_device, m_device, m_transfer};
        vk_descriptor_allocator m_descriptors{m_device};
        vk_query_pool m_queries{m_device, m_frame};
        vk_swapchain m_swapchain{
            m_instance, m_physical_device, m_device, m_frame, [this] { return recreate_swapchain(); }};

        // Serialises the multi-buffered region sync a bind performs
        // (ensure_host_region_current), which the secondary encoders of
        // a parallel render pass reach from several threads at once (see
        // the file comment). Uncontended on the serial path. The
        // pipeline variants synchronise per variant
        // (vk_graphics_variant_table).
        std::mutex m_host_region_mutex;

        // The pre-warm list (prewarm_attachment_formats), the job pool
        // ahead-of-draw compiles run on, and what they have compiled
        // (compile_stats); the counters are bumped from compile jobs and
        // recording threads.
        std::vector<attachment_formats> m_prewarm_formats;
        core::job_pool* m_compile_jobs{nullptr};
        std::atomic<uint64_t> m_compiled_ahead{0};
        std::atomic<uint64_t> m_compiled_while_recording{0};
        std::atomic<uint32_t> m_compiled_this_frame{0};

        // Every native sampler, deduplicated by normalized descriptor.
        // Textures' own samplers, standalone samplers and the fallback
        // name its entries without owning them; quit destroys them.
        gpu::sampler_cache m_sampler_cache;

        // An entry of m_sampler_cache.
        VkSampler m_fallback_sampler{VK_NULL_HANDLE};

        // The per-frame upload allocator (device::allocate_upload): one
        // host-visible stream_data buffer, never replicated per frame
        // slot, partitioned by m_upload_ring. begin_frame retires the
        // slices of the frame that last used the slot and end_frame
        // closes the frame's. m_upload_mutex serialises allocations from
        // secondary recording lanes.
        buffer m_upload_buffer{};
        std::byte* m_upload_mapped{nullptr};
        size_t m_upload_alignment{256};
        gpu::upload_ring m_upload_ring;
        std::mutex m_upload_mutex;
        bool m_upload_full_reported{false};

        // The bindless tier (gpu/bindless.hpp): one update-after-bind
        // descriptor set from a pool of its own, registered in the
        // bind-group tables as m_bindless_layout / m_bindless_group, and
        // the slot bookkeeping of its two tables. m_bindless_mutex
        // serialises slot allocation and the writes to the set.
        VkDescriptorPool m_bindless_pool{VK_NULL_HANDLE};
        VkDescriptorSet m_bindless_set{VK_NULL_HANDLE};
        bind_group_layout m_bindless_layout{};
        bind_group m_bindless_group{};
        gpu::bindless_slot_allocator m_bindless_textures;
        gpu::bindless_slot_allocator m_bindless_samplers;
        // Sampler-table slots by VkSampler (as a 64-bit handle).
        std::unordered_map<uint64_t, bindless_index> m_sampler_bindless_slots;
        mutable std::mutex m_bindless_mutex;
        bool m_bindless_textures_full_reported{false};
        bool m_bindless_samplers_full_reported{false};

        // The level set_texture_anisotropy was given, before the
        // feature and limit clamp create_texture applies.
        float m_texture_anisotropy{1.0f};

        // end_frame has already raised the device loss to the main
        // loop, so it is thrown exactly once.
        bool m_device_lost_thrown{false};

        // When a frame that presented inside itself presents its final
        // image (present_intermediate), and whether this frame did.
        frame_pacer m_pacer;
        bool m_presented_intermediate{false};
        // The command encoders that drew the swapchain and are not yet
        // submitted or dropped.
        int m_swapchain_encoders{0};

        render_target m_swapchain_target{};
        // The swapchain generation and the metadata revision last handed
        // to vkSetHdrMetadataEXT; see apply_display_output.
        uint64_t m_hdr_metadata_generation{0};
        uint32_t m_hdr_metadata_applied_revision{0};

        bool m_initialised{false};

        // Placeholder textures for unset sampler bindings; see
        // default_texture().
        texture m_default_texture_2d{};
        texture m_default_texture_cube{};
    };
} // namespace rendering_engine::gpu::backend::vulkan
