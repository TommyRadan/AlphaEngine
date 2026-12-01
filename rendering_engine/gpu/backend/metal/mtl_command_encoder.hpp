// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_command_encoder.hpp
 * @brief The Metal command encoder and its render and compute pass encoders.
 *
 * A @c mtl_command_encoder records into one @c MTL::CommandBuffer of the
 * device's queue, created at its first use, and @c mtl_device::submit
 * commits it. A render pass over the swapchain opens a
 * @c MTL::RenderCommandEncoder on this frame's drawable, with the
 * descriptor's load and store actions and clear values, so the clear and
 * the store happen; every other pass, and the draws, dispatches and
 * copies, are accepted and dropped (see @ref mtl_stage).
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include <rendering_engine/gpu/command_encoder.hpp>

namespace MTL
{
    class BlitCommandEncoder;
    class CommandBuffer;
    class RenderCommandEncoder;
} // namespace MTL

namespace rendering_engine::gpu::backend::metal
{
    class mtl_device;

    class mtl_render_pass_encoder final : public render_pass_encoder
    {
    public:
        // A pass @p open on @p device (counted in the frame's statistics),
        // recording into @p encoder, which it takes ownership of (retained;
        // null for a pass whose commands are not encoded). A pass that is
        // not open records nothing.
        mtl_render_pass_encoder(mtl_device& device, bool open, MTL::RenderCommandEncoder* encoder, bool parallel);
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

        // Whether a draw-level call may record here: an open pass that is
        // not the primary of a parallel pass.
        bool inline_recording();
        void tally_draw(uint32_t vertex_count);
        void tally_draw_indexed(uint32_t index_count);

        mtl_device& m_device;
        MTL::RenderCommandEncoder* m_encoder{nullptr};
        bool m_open{false};
        bool m_parallel{false};
        bool m_secondary{false};
        bool m_ended{false};
        bool m_executed{false};
        bool m_inline_reported{false};
        draw_tally m_tally{};
    };

    class mtl_compute_pass_encoder final : public compute_pass_encoder
    {
    public:
        void set_pipeline(pipeline pipeline_handle) override;
        void set_bind_group(uint32_t group,
                            bind_group bind_group_handle,
                            std::span<const uint32_t> dynamic_offsets) override;
        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override;
        void end() override;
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
