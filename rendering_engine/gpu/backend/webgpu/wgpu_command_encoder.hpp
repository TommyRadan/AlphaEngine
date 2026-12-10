// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wgpu_command_encoder.hpp
 * @brief The WebGPU backend's command, render pass and compute pass encoders.
 *
 * A pass encoder keeps the pipeline, bind groups, dynamic offsets and push constants the engine set, and applies
 * them at the next draw or dispatch, when the device resolves the WebGPU pipeline and bind groups for that
 * combination (@ref wgpu_device::resolve). A secondary encoder of a parallel pass records its commands into a list
 * on whichever thread records it, and the pass replays the list, on the main thread, when it executes it.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/pipeline.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    class wgpu_device;

    /** @brief The vertex buffer slots a pass tracks the strides of. */
    constexpr uint32_t max_vertex_buffers = 8;

    /** @brief What a pass applies before a draw or dispatch: the pipeline and bind groups the engine set. */
    struct pass_bindings
    {
        pipeline pipeline_handle{};
        // The stride each vertex buffer was bound with (0: the pipeline's).
        std::array<uint32_t, max_vertex_buffers> strides{};
        std::array<bind_group, max_bind_groups> groups{};
        std::array<std::vector<uint32_t>, max_bind_groups> offsets{};
        std::array<std::byte, min_push_constants_size> push{};
        bool resolve_needed{true};
        bool push_changed{true};
    };

    class wgpu_render_pass_encoder final : public render_pass_encoder
    {
    public:
        wgpu_render_pass_encoder(wgpu_device& device,
                                 wgpu::RenderPassEncoder pass,
                                 const attachment_formats& formats,
                                 uint32_t width,
                                 uint32_t height);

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
        // Resolves and applies what the engine set; false to skip the draw.
        bool prepare();

        wgpu_device& m_device;
        wgpu::RenderPassEncoder m_pass;
        attachment_formats m_formats;
        uint32_t m_width{0};
        uint32_t m_height{0};
        pass_bindings m_bindings;
        wgpu::RenderPipeline m_applied_pipeline;
        std::array<wgpu::BindGroup, max_bind_groups> m_applied_groups{};
        std::array<std::vector<uint32_t>, max_bind_groups> m_applied_offsets{};
        std::array<wgpu::BindGroup, max_bind_groups> m_resolved_groups{};
        uint32_t m_resolved_group_count{0};
        wgpu::RenderPipeline m_resolved_pipeline;
        bool m_resolved_valid{false};
        bool m_resolved_push{false};
        uint32_t m_push_offset{0};
        bool m_ended{false};
    };

    /**
     * @brief A secondary encoder of a parallel pass: records the engine's calls, on any thread, for the pass to
     *        replay when it executes it.
     */
    class wgpu_recorded_pass_encoder final : public render_pass_encoder
    {
    public:
        explicit wgpu_recorded_pass_encoder(wgpu_render_pass_encoder& owner) : m_owner{owner} {}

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

        /** @brief Replays the recorded calls into @p target. */
        void replay(render_pass_encoder& target) const;

        const wgpu_render_pass_encoder& owner() const noexcept
        {
            return m_owner;
        }

    private:
        wgpu_render_pass_encoder& m_owner;
        std::vector<std::function<void(render_pass_encoder&)>> m_commands;
    };

    class wgpu_compute_pass_encoder final : public compute_pass_encoder
    {
    public:
        wgpu_compute_pass_encoder(wgpu_device& device, wgpu::ComputePassEncoder pass);

        void set_pipeline(pipeline pipeline_handle) override;
        void set_bind_group(uint32_t group,
                            bind_group bind_group_handle,
                            std::span<const uint32_t> dynamic_offsets) override;
        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override;
        void end() override;

    private:
        bool prepare();

        wgpu_device& m_device;
        wgpu::ComputePassEncoder m_pass;
        pass_bindings m_bindings;
        bool m_ended{false};
    };

    class wgpu_command_encoder final : public command_encoder
    {
    public:
        wgpu_command_encoder(wgpu_device& device, wgpu::CommandEncoder encoder);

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

        /** @brief The recorded commands, for the device to submit. */
        wgpu::CommandBuffer finish();

    private:
        wgpu_device& m_device;
        wgpu::CommandEncoder m_encoder;
    };
} // namespace rendering_engine::gpu::backend::webgpu
