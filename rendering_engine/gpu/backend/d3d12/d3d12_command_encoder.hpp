// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_command_encoder.hpp
 * @brief The Direct3D 12 command encoder and its render and compute pass
 *        encoders.
 *
 * Internal to the backend. An encoder opens a command list of the current
 * frame on the first command that records anything, and
 * @ref d3d12_command_encoder::finish closes the list after returning every
 * resource it moved out of its resting state: the swapchain's current
 * buffer rests in @c PRESENT between lists, and a render pass over the
 * swapchain moves it to @c RENDER_TARGET first. A render pass binds its
 * target's views and records its clears; a pass encoder sets the viewport
 * and scissor, and accepts and drops what needs pipelines.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_device;

    class d3d12_command_encoder final : public command_encoder
    {
    public:
        explicit d3d12_command_encoder(d3d12_device& device);
        ~d3d12_command_encoder() override;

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

        /**
         * @brief Returns what the list moved out of its resting states and
         *        hands the open list over for submission; null when nothing
         *        was recorded.
         */
        ID3D12GraphicsCommandList* finish();

        /** @brief Whether the list renders into the swapchain's current buffer. */
        bool wrote_swapchain() const noexcept
        {
            return m_swapchain_buffer != nullptr;
        }

    private:
        ID3D12GraphicsCommandList* list();

        d3d12_device& m_device;
        ID3D12GraphicsCommandList* m_list{nullptr};
        // The swapchain buffer this list moved to RENDER_TARGET, which it
        // returns to PRESENT in finish.
        ID3D12Resource* m_swapchain_buffer{nullptr};
    };

    class d3d12_render_pass_encoder final : public render_pass_encoder
    {
    public:
        /** @brief A pass recording into @p list (null for a pass that records nothing) over a @p width x @p height
         * target. */
        d3d12_render_pass_encoder(ID3D12GraphicsCommandList* list, uint32_t width, uint32_t height);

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
        ID3D12GraphicsCommandList* m_list{nullptr};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };

    class d3d12_compute_pass_encoder final : public compute_pass_encoder
    {
    public:
        void set_pipeline(pipeline pipeline_handle) override;
        void set_bind_group(uint32_t group,
                            bind_group bind_group_handle,
                            std::span<const uint32_t> dynamic_offsets) override;
        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override;
        void end() override;
    };
} // namespace rendering_engine::gpu::backend::d3d12
