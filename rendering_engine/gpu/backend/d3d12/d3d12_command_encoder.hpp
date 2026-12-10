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
 * encoder (a parallel pass's chunk) records into a command list of its
 * own, opened on the main thread with the pass's targets bound; on
 * @c execute_secondary the pass's list ends, the secondary's is queued
 * after it, and the pass continues in a new list with its targets, its
 * viewport and scissor bound again and its pipeline, groups and push
 * constants bound again by its next draw.
 */

#pragma once

#include <array>
#include <cstdint>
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
        void build_bottom_level(acceleration_structure target, acceleration_structure_build_mode mode) override;
        void build_top_level(acceleration_structure target,
                             std::span<const acceleration_structure_instance> instances,
                             acceleration_structure_build_mode mode) override;
        void compact_acceleration_structure(acceleration_structure target, acceleration_structure source) override;
        void push_debug_group(const char* name) override;
        void pop_debug_group() override;
        void reset_queries(query_set set, uint32_t first, uint32_t count) override;
        void write_timestamp(query_set set, uint32_t index) override;

        /**
         * @brief Returns what the recording moved out of its resting states
         *        and hands its lists over for execution, in order; empty
         *        when nothing was recorded.
         */
        std::vector<ID3D12GraphicsCommandList*> finish();

        /** @brief Whether the list renders into the swapchain's current buffer. */
        bool wrote_swapchain() const noexcept
        {
            return m_wrote_swapchain;
        }

        /** @brief The open list, opened (with the descriptor heaps bound) on first use. */
        ID3D12GraphicsCommandList* list();

        /**
         * @brief Ends the open list's part of the recording, queues @p inserted
         *        (a parallel pass's secondary) after it, and opens the list
         *        the recording continues in, which it returns.
         */
        ID3D12GraphicsCommandList* splice(ID3D12GraphicsCommandList* inserted);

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
        // Lists ended by a splice, in execution order, ahead of m_list.
        std::vector<ID3D12GraphicsCommandList*> m_ended;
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

    /** @brief The views a render pass draws into, bound again on every list the pass records into. */
    struct d3d12_pass_targets
    {
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, max_color_attachments> rtvs{};
        uint32_t rtv_count{0};
        D3D12_CPU_DESCRIPTOR_HANDLE dsv{0};
        // The shading rate image the pass reads (tier 2), or null.
        ID3D12Resource* shading_rate_image{nullptr};
    };

    class d3d12_render_pass_encoder final : public render_pass_encoder
    {
    public:
        /**
         * @brief A pass of @p owner recording into @p list, drawing into
         *        @p targets with @p formats, @p width x @p height; a null
         *        @p list records nothing.
         */
        d3d12_render_pass_encoder(d3d12_device& device,
                                  d3d12_command_encoder* owner,
                                  ID3D12GraphicsCommandList* list,
                                  const d3d12_pass_targets& targets,
                                  const attachment_formats& formats,
                                  uint32_t width,
                                  uint32_t height,
                                  bool takes_secondaries);
        ~d3d12_render_pass_encoder() override;

        d3d12_render_pass_encoder(const d3d12_render_pass_encoder&) = delete;
        d3d12_render_pass_encoder& operator=(const d3d12_render_pass_encoder&) = delete;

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
        void set_shading_rate(shading_rate rate, bool use_image) override;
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
        void draw_mesh_tasks(uint32_t x, uint32_t y, uint32_t z) override;
        void
        draw_mesh_tasks_indirect(buffer indirect_buffer, size_t offset, uint32_t draw_count, uint32_t stride) override;
        void draw_mesh_tasks_indirect_count(buffer indirect_buffer,
                                            size_t offset,
                                            buffer count_buffer,
                                            size_t count_offset,
                                            uint32_t max_draw_count,
                                            uint32_t stride) override;
        std::unique_ptr<render_pass_encoder> begin_secondary(uint32_t lane) override;
        void execute_secondary(render_pass_encoder& secondary) override;
        void end() override;

        /** @brief Binds the pass's targets, viewport, scissor and stencil reference on its list. */
        void bind_targets();

        /** @brief The list the pass records into now; null for a pass that records nothing. */
        ID3D12GraphicsCommandList* native_list() const noexcept
        {
            return m_list;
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
        // A secondary of @p primary, recording into @p list of its own.
        d3d12_render_pass_encoder(d3d12_render_pass_encoder& primary, ID3D12GraphicsCommandList* list);

        void apply_group(uint32_t group);
        void apply_push_constants();
        // Whether a mesh pipeline is bound to launch mesh tasks with,
        // logging @p what when another pipeline is.
        bool mesh_pipeline_bound(const char* what) const;
        // m_list as the interface that launches mesh tasks; null when the
        // runtime has none.
        ID3D12GraphicsCommandList6* mesh_list();
        // Sets the pass's shading rate and image on m_list
        // (RSSetShadingRate, RSSetShadingRateImage), where the device has
        // variable-rate shading.
        void apply_shading_rate();

        d3d12_device& m_device;
        d3d12_command_encoder* m_owner{nullptr};
        ID3D12GraphicsCommandList* m_list{nullptr};
        d3d12_pass_targets m_targets{};
        attachment_formats m_formats{};
        uint32_t m_width{0};
        uint32_t m_height{0};
        D3D12_VIEWPORT m_viewport{};
        D3D12_RECT m_scissor{};
        bool m_takes_secondaries{false};
        d3d12_render_pass_encoder* m_primary{nullptr};
        d3d12_pipeline* m_pipeline{nullptr};
        ID3D12RootSignature* m_root{nullptr};
        d3d12_root_bindings m_bindings{};
        uint32_t m_stencil_reference{0};
        // The rate set_shading_rate last set, which a new list of the pass
        // takes again.
        shading_rate m_shading_rate{shading_rate::r1x1};
        bool m_use_shading_rate_image{false};
        bool m_ended{false};
        // m_list's ID3D12GraphicsCommandList6, queried on the first mesh
        // launch into that list.
        com_ptr<ID3D12GraphicsCommandList6> m_mesh_list;
        ID3D12GraphicsCommandList* m_mesh_list_of{nullptr};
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
