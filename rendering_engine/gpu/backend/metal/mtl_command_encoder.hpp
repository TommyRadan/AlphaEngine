// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_command_encoder.hpp
 * @brief The Metal command encoder and its render and compute pass encoders.
 *
 * A @c mtl_command_encoder records into one @c MTL::CommandBuffer of the
 * device's queue, created at its first use, and @c mtl_device::submit
 * commits it. A render pass is a @c MTL::RenderCommandEncoder over the
 * target's attachments; a compute pass a @c MTL::ComputeCommandEncoder;
 * a copy a blit encoder of its own.
 *
 * A render pass resolves its pipeline state at the draw: the pipeline's
 * variant for the pass's attachment formats and the vertex strides bound
 * (@c set_vertex_buffer's stride override picks a variant of its own, as
 * Metal bakes strides into the state). A bind group binds its argument
 * buffer at the group's buffer index of every stage and makes the
 * resources it refers to resident (@c useResource); the dynamic offsets
 * and the push-constant block are bytes the encoder keeps and binds at
 * their buffer indices (mtl_argument_layout.hpp).
 *
 * A pass begun with @c render_pass_descriptor::parallel is a
 * @c MTL::ParallelRenderCommandEncoder, and each secondary a render
 * encoder of it, recorded on its own thread; Metal runs them in the order
 * they were made, the order @c execute_secondary splices them in.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <rendering_engine/gpu/backend/metal/mtl_argument_layout.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/pipeline.hpp>

namespace MTL
{
    class BlitCommandEncoder;
    class Buffer;
    class ParallelRenderCommandEncoder;
    class RenderPassDescriptor;
    class CommandBuffer;
    class ComputeCommandEncoder;
    class RenderCommandEncoder;
    class RenderPipelineState;
} // namespace MTL

namespace rendering_engine::gpu::backend::metal
{
    class mtl_device;
    struct mtl_pipeline;

    /// @brief The bytes of the push-constant block an encoder keeps.
    constexpr uint32_t push_constant_capacity = 256;

    class mtl_render_pass_encoder final : public render_pass_encoder
    {
    public:
        // A pass @p open on @p device (counted in the frame's statistics),
        // recording into @p encoder, which it takes ownership of (retained;
        // null for the primary of a parallel pass). A pass that is not
        // open records nothing.
        // @p formats and the extent describe the pass's target.
        mtl_render_pass_encoder(mtl_device& device,
                                bool open,
                                MTL::RenderCommandEncoder* encoder,
                                bool parallel,
                                const attachment_formats& formats,
                                uint32_t width,
                                uint32_t height);
        ~mtl_render_pass_encoder() override;

        mtl_render_pass_encoder(const mtl_render_pass_encoder&) = delete;
        mtl_render_pass_encoder& operator=(const mtl_render_pass_encoder&) = delete;

        void set_pipeline(pipeline pipeline_handle) override;
        void set_vertex_buffer(uint32_t slot, buffer buffer_handle, size_t offset, uint32_t stride_override) override;
        void set_index_buffer(buffer buffer_handle, index_format format) override;
        void set_bind_group(uint32_t group,
                            bind_group bind_group_handle,
                            std::span<const uint32_t> dynamic_offsets) override;
        void push_constants(shader_stages stages, uint32_t offset, uint32_t size, const void* data) override;
        void set_viewport(int x, int y, int width, int height) override;
        void set_scissor(int x, int y, int width, int height) override;
        void set_stencil_reference(uint32_t reference) override;
        void
        draw(uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance) override;
        void draw_indexed(uint32_t index_count,
                          uint32_t instance_count,
                          uint32_t first_index,
                          int32_t base_vertex,
                          uint32_t first_instance) override;
        void draw_indexed_indirect(buffer indirect_buffer, size_t offset) override;
        void multi_draw_indexed_indirect(buffer indirect_buffer,
                                         size_t offset,
                                         uint32_t draw_count,
                                         uint32_t stride) override;
        void draw_indexed_indirect_count(buffer indirect_buffer,
                                         size_t offset,
                                         buffer count_buffer,
                                         size_t count_offset,
                                         uint32_t max_draw_count,
                                         uint32_t stride) override;
        std::unique_ptr<render_pass_encoder> begin_secondary(uint32_t lane) override;
        void execute_secondary(render_pass_encoder& secondary) override;
        void end() override;

        // The parallel encoder of a pass begun with
        // @c render_pass_descriptor::parallel, which the pass takes
        // ownership of (retained).
        void set_parallel_encoder(MTL::ParallelRenderCommandEncoder* encoder);
        // The descriptor the pass was begun with (retained).
        void set_pass_descriptor(MTL::RenderPassDescriptor* descriptor);
        void set_command_buffer(MTL::CommandBuffer* command_buffer)
        {
            m_command_buffer = command_buffer;
        }

        // For a renderer that records into the pass itself (the ImGui
        // overlay): the render encoder, the descriptor and the command
        // buffer, and the call that tells the pass its bound state is no
        // longer what it set.
        MTL::RenderCommandEncoder* native_encoder() const noexcept
        {
            return m_encoder;
        }
        MTL::RenderPassDescriptor* pass_descriptor() const noexcept
        {
            return m_pass_descriptor;
        }
        MTL::CommandBuffer* command_buffer() const noexcept
        {
            return m_command_buffer;
        }
        void invalidate_state();

    private:
        // The draws a secondary recorded, added to the frame's statistics
        // when it is executed.
        struct draw_tally
        {
            uint32_t draws{0};
            uint32_t vertices{0};
            uint32_t draws_indexed{0};
            uint32_t indices{0};
        };

        // Whether a call may record here: an open pass that is not the
        // primary of a parallel pass.
        bool inline_recording();
        // Binds the pipeline state the next draw needs; false, recording
        // nothing, when there is none.
        bool prepare_draw();
        void bind_offsets();
        void bind_push_constants();
        void reset_viewport();
        void tally_draw(uint32_t vertex_count);
        void tally_draw_indexed(uint32_t index_count);

        mtl_device& m_device;
        MTL::RenderCommandEncoder* m_encoder{nullptr};
        attachment_formats m_formats{};
        uint32_t m_width{0};
        uint32_t m_height{0};
        bool m_open{false};
        bool m_parallel{false};
        bool m_secondary{false};
        bool m_ended{false};
        bool m_executed{false};
        bool m_inline_reported{false};
        bool m_push_reported{false};

        mtl_pipeline* m_pipeline{nullptr};
        pipeline m_pipeline_handle{};
        std::array<uint32_t, max_vertex_buffers> m_strides{};
        // The stride override each slot was last bound with (0 for none),
        // which outlives a pipeline change as Vulkan's dynamic stride does.
        std::array<uint32_t, max_vertex_buffers> m_bound_strides{};
        MTL::RenderPipelineState* m_bound_state{nullptr};
        bool m_state_dirty{false};
        MTL::Buffer* m_index_buffer{nullptr};
        index_format m_index_format{index_format::uint32};
        bool m_scissor_empty{false};
        std::array<bind_group, max_bind_groups> m_groups{};
        std::array<uint32_t, dynamic_offset_count> m_offsets{};
        std::array<uint8_t, push_constant_capacity> m_push{};

        MTL::ParallelRenderCommandEncoder* m_parallel_encoder{nullptr};
        MTL::RenderPassDescriptor* m_pass_descriptor{nullptr};
        MTL::CommandBuffer* m_command_buffer{nullptr};
        // A secondary's place among its pass's secondaries, the pass that
        // began it and what it drew; a pass's count of secondaries begun
        // and executed.
        uint32_t m_order{0};
        const mtl_render_pass_encoder* m_owner{nullptr};
        draw_tally m_tally{};
        uint32_t m_secondaries_begun{0};
        uint32_t m_secondaries_executed{0};
    };

    class mtl_compute_pass_encoder final : public compute_pass_encoder
    {
    public:
        // Takes ownership of @p encoder (retained).
        mtl_compute_pass_encoder(mtl_device& device, MTL::ComputeCommandEncoder* encoder);
        ~mtl_compute_pass_encoder() override;

        mtl_compute_pass_encoder(const mtl_compute_pass_encoder&) = delete;
        mtl_compute_pass_encoder& operator=(const mtl_compute_pass_encoder&) = delete;

        void set_pipeline(pipeline pipeline_handle) override;
        void set_bind_group(uint32_t group,
                            bind_group bind_group_handle,
                            std::span<const uint32_t> dynamic_offsets) override;
        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override;
        void end() override;

    private:
        mtl_device& m_device;
        MTL::ComputeCommandEncoder* m_encoder{nullptr};
        mtl_pipeline* m_pipeline{nullptr};
        std::array<uint32_t, dynamic_offset_count> m_offsets{};
        bool m_ended{false};
    };

    class mtl_command_encoder final : public command_encoder
    {
    public:
        explicit mtl_command_encoder(mtl_device& device);
        ~mtl_command_encoder() override;

        mtl_command_encoder(const mtl_command_encoder&) = delete;
        mtl_command_encoder& operator=(const mtl_command_encoder&) = delete;

        std::unique_ptr<render_pass_encoder> begin_render_pass(const render_pass_descriptor& descriptor) override;
        std::unique_ptr<compute_pass_encoder> begin_compute_pass() override;
        void copy_buffer_to_buffer(buffer src, size_t src_offset, buffer dst, size_t dst_offset, size_t size) override;
        void clear_buffer(buffer buffer_handle, size_t offset, size_t size, uint32_t value) override;
        void enter_states(std::span<const texture_state_use> uses) override;
        void
        copy_buffer_to_texture(buffer src, size_t src_offset, texture dst, const texture_copy_region& region) override;
        void
        copy_texture_to_buffer(texture src, const texture_copy_region& region, buffer dst, size_t dst_offset) override;
        void push_debug_group(const char* name) override;
        void pop_debug_group() override;
        void reset_queries(query_set set, uint32_t first, uint32_t count) override;
        void write_timestamp(query_set set, uint32_t index) override;

        // The command buffer recorded so far (null when nothing was
        // recorded), handed to the device's submit; the encoder no longer
        // owns it.
        MTL::CommandBuffer* take_command_buffer();

    private:
        MTL::CommandBuffer* command_buffer();
        // A blit encoder on the command buffer, for one copy; the caller ends it.
        MTL::BlitCommandEncoder* blit_encoder();

        mtl_device& m_device;
        MTL::CommandBuffer* m_command_buffer{nullptr};
    };
} // namespace rendering_engine::gpu::backend::metal
