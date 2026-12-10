// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file command_encoder.hpp
 * @brief Command-recording interfaces.
 *
 * The shape mirrors the WebGPU / Vulkan recording model: a
 * @ref command_encoder begins zero or more @ref render_pass_encoder
 * scopes and is then submitted through the device. The Vulkan backend
 * records every call into a @c VkCommandBuffer that @c device::submit
 * queues.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include <core/export.hpp>
#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/shading_rate.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /// A texture and the state the work recorded next needs it in (see @ref command_encoder::enter_states).
    struct texture_state_use
    {
        texture tex{};
        resource_state state{resource_state::shader_read};
    };

    struct ALPHA_API render_pass_encoder
    {
        // Out-of-line virtual destructor: pins the vtable and
        // typeinfo to @c command_encoder.cpp.
        virtual ~render_pass_encoder();

        // Bind the pipeline state object that subsequent draws will
        // execute against. Must be called before any draw.
        virtual void set_pipeline(pipeline pipeline_handle) = 0;

        // Bind a vertex buffer to the layout slot @p slot. @p slot
        // must match an entry in the active pipeline's
        // @c vertex_buffers vector. @p stride_override, if non-zero,
        // replaces the pipeline-baked stride for this binding so a
        // single shared pipeline can host renderables with
        // different vertex record sizes that share a common
        // attribute prefix.
        virtual void
        set_vertex_buffer(uint32_t slot, buffer buffer_handle, size_t offset = 0, uint32_t stride_override = 0) = 0;

        // Bind an index buffer for subsequent @c draw_indexed calls.
        // @p format selects the index width.
        virtual void set_index_buffer(buffer buffer_handle, index_format format) = 0;

        // Bind a pre-constructed @c bind_group to the layout slot
        // @p group. The pipeline must have been created with a
        // matching @c bind_group_layout at the same index.
        // @p dynamic_offsets carries one byte offset per slot of the
        // group's layout that sets @c has_dynamic_offset, in ascending
        // binding order (Vulkan's @c pDynamicOffsets rule), and must be
        // empty for a layout without one; each is added to that slot's
        // bound range, must be a multiple of
        // @c device_limits::uniform_buffer_offset_alignment and must keep
        // the range inside the buffer. A group whose count does not match
        // is reported and not bound. The same group may be bound again
        // with other offsets — that is the point: one group over one
        // buffer serves every draw.
        virtual void set_bind_group(uint32_t group,
                                    bind_group bind_group_handle,
                                    std::span<const uint32_t> dynamic_offsets = {}) = 0;

        // Write @p size bytes from @p data into the bound pipeline's push
        // constants at byte @p offset, for the draws recorded after it
        // (@c vkCmdPushConstants; the bytes are copied at the call).
        // The bytes must lie in one of the pipeline's
        // @c pipeline_descriptor::push_constant_ranges, and @p stages
        // must be exactly that range's stages; @p offset and @p size are
        // multiples of 4. A push that does not fit the bound pipeline is
        // reported once per pass and dropped. Pushed values survive a
        // switch to a pipeline that declares the same ranges.
        virtual void push_constants(shader_stages stages, uint32_t offset, uint32_t size, const void* data) = 0;

        // Override the pass-default viewport. Most callers can leave
        // this alone — @c command_encoder::begin_render_pass sets the
        // viewport to the target's full extent automatically. @p x /
        // @p y are the rectangle's top-left corner, in pixels from the
        // target's top-left corner; NDC maps onto it y-up (see
        // coordinate_convention.hpp). Also resets the scissor rectangle
        // to the same extent.
        virtual void set_viewport(int x, int y, int width, int height) = 0;

        // Restrict rasterisation to the given rectangle (top-left
        // origin, like @ref set_viewport). The pass begins with the
        // scissor covering the whole target; a rectangle of zero
        // width or height discards every fragment.
        virtual void set_scissor(int x, int y, int width, int height) = 0;

        // The reference value the active pipeline's stencil test
        // compares against (both faces). Dynamic state: it may change
        // between draws without a new pipeline. Ignored by pipelines
        // whose @c stencil_state is disabled.
        virtual void set_stencil_reference(uint32_t reference) = 0;

        // Issue an unindexed draw of @p vertex_count vertices,
        // starting at vertex index @p first_vertex, @p instance_count
        // times. Per-instance vertex streams start at record
        // @p first_instance (@c vkCmdDraw).
        virtual void draw(uint32_t vertex_count,
                          uint32_t instance_count = 1,
                          uint32_t first_vertex = 0,
                          uint32_t first_instance = 0) = 0;

        // Issue an indexed draw of @p index_count indices, starting
        // at index @p first_index in the bound index buffer,
        // @p instance_count times. @p base_vertex is added to every
        // index before the vertex fetch, so several meshes can share
        // one vertex buffer; per-instance streams start at record
        // @p first_instance (@c vkCmdDrawIndexed).
        virtual void draw_indexed(uint32_t index_count,
                                  uint32_t instance_count = 1,
                                  uint32_t first_index = 0,
                                  int32_t base_vertex = 0,
                                  uint32_t first_instance = 0) = 0;

        // Issue an indexed draw whose parameters are sourced from
        // @p indirect_buffer at @p offset. The buffer record at that
        // offset is a five-uint32 @c indexCount, @c instanceCount,
        // @c firstIndex, @c vertexOffset, @c firstInstance — the
        // shape of Vulkan's @c VkDrawIndexedIndirectCommand. The buffer
        // must have been created with @c buffer_usage_indirect.
        virtual void draw_indexed_indirect(buffer indirect_buffer, size_t offset = 0) = 0;

        // Issue @p draw_count back-to-back indexed indirect draws,
        // each with the same five-uint32 record described in
        // @ref draw_indexed_indirect. @p stride is the byte stride
        // between consecutive records (typically 20 for tightly
        // packed records). Maps to @c vkCmdDrawIndexedIndirect, issued
        // once per record on a device without
        // @c device_features::multi_draw_indirect.
        virtual void
        multi_draw_indexed_indirect(buffer indirect_buffer, size_t offset, uint32_t draw_count, uint32_t stride) = 0;

        // Issue the indexed indirect draws whose records start at byte
        // @p offset of @p indirect_buffer, @p stride bytes apart, as many as
        // the 32-bit count at byte @p count_offset of @p count_buffer says,
        // but no more than @p max_draw_count. A compute pass writes both on
        // the GPU, so the CPU never learns how many draws there are. On a
        // device without @c device_features::draw_indirect_count every one
        // of the @p max_draw_count records is issued (as
        // @ref multi_draw_indexed_indirect would), so the writer of the
        // records keeps every one past the count at zero instances.
        virtual void draw_indexed_indirect_count(buffer indirect_buffer,
                                                 size_t offset,
                                                 buffer count_buffer,
                                                 size_t count_offset,
                                                 uint32_t max_draw_count,
                                                 uint32_t stride) = 0;

        // Launch @p x by @p y by @p z workgroups of the bound mesh
        // pipeline's first stage (its task stage, else its mesh stage),
        // on a device with @c device_features::mesh_shader
        // (@c vkCmdDrawMeshTasksEXT). A backend without mesh shaders
        // logs the call and draws nothing.
        virtual void draw_mesh_tasks(uint32_t x, uint32_t y = 1, uint32_t z = 1);

        // Issue @p draw_count mesh-task launches whose workgroup counts
        // are read from @p indirect_buffer at byte @p offset, @p stride
        // bytes apart, each three uint32s, x, y and z (the shape of
        // @c VkDrawMeshTasksIndirectCommandEXT, 12 bytes).
        virtual void
        draw_mesh_tasks_indirect(buffer indirect_buffer, size_t offset, uint32_t draw_count, uint32_t stride);

        // As @ref draw_mesh_tasks_indirect, as many launches as the 32-bit
        // count at byte @p count_offset of @p count_buffer says, but no
        // more than @p max_draw_count; without
        // @c device_features::draw_indirect_count every one of the
        // @p max_draw_count records is issued, so the writer keeps every
        // record past the count at zero workgroups.
        virtual void draw_mesh_tasks_indirect_count(buffer indirect_buffer,
                                                    size_t offset,
                                                    buffer count_buffer,
                                                    size_t count_offset,
                                                    uint32_t max_draw_count,
                                                    uint32_t stride);

        // The rate the draws after this call shade at (gpu/shading_rate.hpp):
        // @p rate, or, with @p use_image on a pass that has a
        // @c render_pass_descriptor::shading_rate_image, the rate of the
        // image's tile under each fragment in its place. A pass starts at
        // 1x1 without the image. On a device without
        // @c device_features::variable_rate_shading it does nothing; a
        // rate above 2x2 on one without @c shading_rate_4x4 shades at
        // 2x2.
        virtual void set_shading_rate(shading_rate rate, bool use_image);

        // Parallel recording. On a pass begun with
        // @c render_pass_descriptor::parallel, opens one secondary
        // encoder that records draws for this pass into a command
        // buffer of its own — inheriting the pass's render target, load
        // ops and attachments, with the viewport and scissor reset to the
        // target's extent like a fresh pass — allocated from recording
        // lane @p lane. A lane is the slot of one recording thread: the
        // secondaries of one lane are recorded by one thread at a time,
        // and two secondaries of different lanes may be recorded
        // concurrently, so a caller that forks its draw list into N
        // chunks opens lanes 0..N-1 here on the thread that owns the
        // primary, records chunk i into secondary i on any thread, calls
        // @ref end on each where it was recorded, and then splices them
        // back in order with @ref execute_secondary on the owning thread.
        // Bound state (pipeline, bind groups, push constants, dynamic
        // state) does not carry into a secondary: each one binds what it
        // draws with. Returns null, with the reason logged, on a pass
        // that was not begun with @c parallel or when the buffer could
        // not be allocated; the caller then has no way to record those
        // draws into this pass.
        virtual std::unique_ptr<render_pass_encoder> begin_secondary(uint32_t lane) = 0;

        // Execute @p secondary, an ended encoder from @ref begin_secondary
        // on this pass, at this point of the pass: the draws it recorded
        // run here, in the order the calls are made. Main thread only,
        // after every thread has finished recording. Each secondary is
        // executed at most once; a secondary that never ended, or that
        // came from another pass, is reported and skipped.
        virtual void execute_secondary(render_pass_encoder& secondary) = 0;

        // Close the pass. After this call no further methods may be
        // invoked on the encoder. The next pass on the same command
        // encoder may target a different render target. On a secondary
        // encoder this ends its command buffer instead, on the thread
        // that recorded it, leaving it for @ref execute_secondary.
        virtual void end() = 0;
    };

    struct ALPHA_API compute_pass_encoder
    {
        // Out-of-line virtual destructor: pins the vtable and
        // typeinfo to @c command_encoder.cpp.
        virtual ~compute_pass_encoder();

        // Bind the compute pipeline subsequent dispatches will
        // execute. The pipeline must have been created via
        // @c device::create_compute_pipeline.
        virtual void set_pipeline(pipeline pipeline_handle) = 0;

        // Bind a pre-constructed @c bind_group to the layout slot
        // @p group. The pipeline must have been created with a
        // matching @c bind_group_layout at the same index.
        // @p dynamic_offsets as for @c render_pass_encoder::set_bind_group.
        virtual void set_bind_group(uint32_t group,
                                    bind_group bind_group_handle,
                                    std::span<const uint32_t> dynamic_offsets = {}) = 0;

        // Dispatch @p group_count_x * @p group_count_y *
        // @p group_count_z workgroups. Workgroup size comes from
        // the @c local_size_x / @c local_size_y / @c local_size_z
        // layout qualifiers baked into the compute shader.
        virtual void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) = 0;

        // Close the pass. After this call no further methods may be
        // invoked on the encoder.
        virtual void end() = 0;
    };

    struct ALPHA_API command_encoder
    {
        // Out-of-line virtual destructor: pins the vtable and
        // typeinfo to @c command_encoder.cpp.
        virtual ~command_encoder();

        // Open a new render pass scope. The returned encoder is
        // single-use: call its methods to record draws, then
        // @ref render_pass_encoder::end before opening another pass.
        // The return type is @c unique_ptr so the backend can keep a
        // small per-pass state object: the Vulkan one wraps the
        // @c vkCmdBeginRenderPass / @c vkCmdEndRenderPass scope on the
        // frame's command buffer.
        virtual std::unique_ptr<render_pass_encoder> begin_render_pass(const render_pass_descriptor& descriptor) = 0;

        // Open a new compute pass scope. Compute passes never carry
        // attachments; bind a pipeline and bind groups, dispatch,
        // and end. May be opened concurrently with render passes
        // only on backends that allow it (Vulkan does not — keep
        // them disjoint).
        virtual std::unique_ptr<compute_pass_encoder> begin_compute_pass() = 0;

        // Copy @p size bytes from @p src starting at @p src_offset
        // to @p dst starting at @p dst_offset. The source buffer
        // must have been created with @c buffer_usage_copy_src and
        // the destination with @c buffer_usage_copy_dst. The two
        // ranges must not overlap.
        virtual void
        copy_buffer_to_buffer(buffer src, size_t src_offset, buffer dst, size_t dst_offset, size_t size) = 0;

        // Fill @p size bytes of @p buffer_handle starting at
        // @p offset with the 32-bit pattern @p value (broadcast as
        // little-endian, as Vulkan's @c vkCmdFillBuffer does). The
        // buffer must have been created with @c buffer_usage_copy_dst.
        virtual void clear_buffer(buffer buffer_handle, size_t offset, size_t size, uint32_t value) = 0;

        // Declare the state every texture of @p uses (all its mips and
        // layers) has to be in when the work recorded next starts: the
        // states a frame graph derives from a pass's declarations, handed
        // over before the pass records. Nothing is recorded here: the
        // transitions join the barrier the next render pass, dispatch or
        // copy issues, and until then the textures are held in these
        // states (see resource_state_tracker::hold_texture), so the
        // return to rest that opens a render pass leaves them alone. A
        // later use moves them on as usual. Every synchronisation the
        // backend records comes from these states and the uses it sees;
        // there is no hand-recorded barrier.
        virtual void enter_states(std::span<const texture_state_use> uses) = 0;

        // Copy @p region of @p dst from the tightly packed texels at
        // @p src_offset in @p src (see @ref texture_copy_region for the
        // layout). The buffer must have been created with
        // @c buffer_usage_copy_src and the texture with
        // @c texture_usage_copy_dst. Must not be recorded while a pass
        // is open. Vulkan records the copy, with the layout
        // transitions around it, into the frame's command buffer so it
        // is ordered against the passes recorded before and after it.
        virtual void
        copy_buffer_to_texture(buffer src, size_t src_offset, texture dst, const texture_copy_region& region) = 0;

        // Copy @p region of @p src into @p dst at @p dst_offset as
        // tightly packed texels. The texture must have been created
        // with @c texture_usage_copy_src (render-target attachments
        // the device allocates have it) and the buffer with
        // @c buffer_usage_copy_dst; a host-visible destination
        // (@c dynamic_data / @c stream_data hint) can then be read
        // back once the frame's work has completed. Must not be
        // recorded while a pass is open.
        virtual void
        copy_texture_to_buffer(texture src, const texture_copy_region& region, buffer dst, size_t dst_offset) = 0;

        // Open / close a named region in the recorded stream for
        // graphics debuggers and the driver's debug output
        // (@c vkCmdBeginDebugUtilsLabelEXT / @c vkCmdEndDebugUtilsLabelEXT
        // when @c VK_EXT_debug_utils was enabled). Groups nest; every
        // push is balanced by a pop before the encoder is submitted.
        // No-ops on a device without @c device_features::debug_labels.
        // Build or refit the bottom-level structure @p target from the
        // geometry it was created with (gpu/acceleration_structure.hpp).
        // The build reads the geometry's buffers after every write
        // recorded before it, and every read recorded after it sees the
        // built structure. Must not be recorded while a pass is open.
        // The default implementation, a backend without ray queries,
        // logs and records nothing.
        virtual void
        build_bottom_level(acceleration_structure target,
                           acceleration_structure_build_mode mode = acceleration_structure_build_mode::build);

        // Build or refit the top-level structure @p target over
        // @p instances, which the backend copies at the call, so the
        // span need not outlive it. An update keeps the instance count
        // and the bottom-level structures of the build it refits. Same
        // ordering and restrictions as @ref build_bottom_level.
        virtual void build_top_level(acceleration_structure target,
                                     std::span<const acceleration_structure_instance> instances,
                                     acceleration_structure_build_mode mode = acceleration_structure_build_mode::build);

        // Copy the built @p source, compacted, into @p target, made by
        // @c device::create_compacted_acceleration_structure.
        virtual void compact_acceleration_structure(acceleration_structure target, acceleration_structure source);

        virtual void push_debug_group(const char* name) = 0;
        virtual void pop_debug_group() = 0;

        // Reset @p count queries of @p set from @p first so they can be
        // written again this frame. Vulkan requires a reset before
        // every write (@c vkCmdResetQueryPool, recorded outside a render
        // pass). Record it before the frame's first @ref write_timestamp
        // into the set.
        virtual void reset_queries(query_set set, uint32_t first, uint32_t count) = 0;

        // Write the GPU's timestamp into query @p index of @p set once
        // every command recorded before this point has completed
        // (@c vkCmdWriteTimestamp at the bottom of the pipe). Read back
        // through @c device::resolve_queries after the frame's work has
        // retired; @c device_limits::timestamp_period_ns converts the
        // ticks. No-op on a device without
        // @c device_features::timestamp_queries.
        virtual void write_timestamp(query_set set, uint32_t index) = 0;
    };
} // namespace rendering_engine::gpu
