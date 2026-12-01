// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_command_encoder.hpp
 * @brief The Direct3D 12 command encoder and its render and compute pass
 *        encoders.
 *
 * Internal to the backend. An encoder opens a command list of the current
 * frame on the first command that records anything, binds the
 * shader-visible descriptor heaps on it, and keeps a
 * @ref resource_state_tracker of what the list moves out of its resting
 * states; @ref d3d12_command_encoder::finish returns everything to rest
 * and hands the list over for execution.
 *
 * A render pass moves its attachments into their states, binds their
 * views and records its clears. A pass encoder binds a pipeline's root
 * signature and state, and keeps the groups and push constants bound so
 * a change of pipeline whose root signature differs re-binds them, as a
 * Vulkan pipeline-layout change keeps compatible sets. A secondary
 * encoder (a parallel pass's chunk) records its commands into a list of
 * its own, replayed into the pass on @c execute_secondary in order.
 */

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/resource_state.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_device;
    struct d3d12_pipeline;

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
         *        hands the list over for execution; null when nothing was
         *        recorded.
         */
        ID3D12GraphicsCommandList* finish();

        /** @brief Whether the list renders into the swapchain's current buffer. */
        bool wrote_swapchain() const noexcept
        {
            return m_wrote_swapchain;
        }

        /** @brief The open list, opened (with the descriptor heaps bound) on first use. */
        ID3D12GraphicsCommandList* list();

        resource_state_tracker& states() noexcept
        {
            return m_states;
        }

        d3d12_device& device() noexcept
        {
            return m_device;
        }

    private:
        d3d12_device& m_device;
        ID3D12GraphicsCommandList* m_list{nullptr};
        resource_state_tracker m_states{};
        bool m_wrote_swapchain{false};
        uint32_t m_debug_depth{0};
    };

    /** @brief What a pass encoder binds through a pipeline's root signature, re-applied when the root signature
     * changes. */
    struct d3d12_root_bindings
    {
        struct group_binding
        {
            bind_group group{};
            std::array<uint32_t, 8> offsets{};
            uint32_t offset_count{0};
        };
        std::array<group_binding, max_bind_groups> groups{};
        std::array<uint32_t, 32> push_words{};
        uint32_t push_end{0};
    };

    class d3d12_render_pass_encoder final : public render_pass_encoder
    {
    public:
        /**
         * @brief A pass recording into @p list over a target with
         *        @p formats, @p width x @p height; a null @p list records
         *        nothing.
         */
        d3d12_render_pass_encoder(d3d12_device& device,
                                  ID3D12GraphicsCommandList* list,
                                  const attachment_formats& formats,
                                  uint32_t width,
                                  uint32_t height,
                                  bool takes_secondaries);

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

        /** @brief The list the pass records into; null for a secondary or a pass that records nothing. */
        ID3D12GraphicsCommandList* native_list() const noexcept
        {
            return m_primary == nullptr ? m_list : nullptr;
        }

        const attachment_formats& formats() const noexcept
        {
            return m_formats;
        }

        /**
         * @brief Forgets the pipeline and root signature bound on the list,
         *        after code outside the encoder (the overlay) bound its own,
         *        so the next draw binds them again.
         */
        void forget_bound_state() noexcept
        {
            m_pipeline = nullptr;
            m_root = nullptr;
        }

    private:
        // A secondary of @p primary: its commands are kept, not recorded.
        d3d12_render_pass_encoder(d3d12_render_pass_encoder& primary);

        // Records now, or keeps @p command for the replay of a secondary.
        bool deferred(std::function<void(d3d12_render_pass_encoder&)> command);
        void apply_group(uint32_t group);
        void apply_push_constants();

        d3d12_device& m_device;
        ID3D12GraphicsCommandList* m_list{nullptr};
        attachment_formats m_formats{};
        uint32_t m_width{0};
        uint32_t m_height{0};
        bool m_takes_secondaries{false};
        d3d12_render_pass_encoder* m_primary{nullptr};
        std::vector<std::function<void(d3d12_render_pass_encoder&)>> m_commands;
        d3d12_pipeline* m_pipeline{nullptr};
        ID3D12RootSignature* m_root{nullptr};
        d3d12_root_bindings m_bindings{};
        uint32_t m_stencil_reference{0};
        bool m_ended{false};
    };

    class d3d12_compute_pass_encoder final : public compute_pass_encoder
    {
    public:
        explicit d3d12_compute_pass_encoder(d3d12_command_encoder& encoder);

        void set_pipeline(pipeline pipeline_handle) override;
        void set_bind_group(uint32_t group,
                            bind_group bind_group_handle,
                            std::span<const uint32_t> dynamic_offsets) override;
        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override;
        void end() override;

    private:
        void apply_group(uint32_t group);

        d3d12_command_encoder& m_encoder;
        d3d12_pipeline* m_pipeline{nullptr};
        ID3D12RootSignature* m_root{nullptr};
        d3d12_root_bindings m_bindings{};
    };
} // namespace rendering_engine::gpu::backend::d3d12
