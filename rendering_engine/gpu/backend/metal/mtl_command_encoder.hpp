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
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Metal/Metal.hpp>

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
    struct mtl_bind_group;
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
        // nothing, when there is none or when it is not of the kind the
        // draw launches (a mesh pipeline for a mesh launch, @p mesh_launch,
        // a vertex pipeline otherwise).
        bool prepare_draw(bool mesh_launch = false);
        // Sets on the encoder the render state the pipeline and the pass
        // ask for where it differs from what is set.
        void apply_render_state();
        // Binds, for each stage of the pipeline, the buffers its function
        // takes that are not bound already: Metal's API validation reports
        // a binding no draw reads, and one set again unchanged.
        void flush_bindings();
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
        // The buffer indices the bound state's functions read.
        uint32_t m_vertex_indices{0};
        uint32_t m_fragment_indices{0};
        uint32_t m_object_indices{0};
        uint32_t m_mesh_indices{0};
        bool m_state_dirty{false};
        bool m_kind_reported{false};
        MTL::Buffer* m_index_buffer{nullptr};
        index_format m_index_format{index_format::uint32};
        bool m_scissor_empty{false};
        // What the pass was handed: each group's record, the dynamic offsets
        // and the push constants, the last two numbered by a version that
        // moves when they change; each vertex buffer slot's buffer and offset.
        std::array<const mtl_bind_group*, max_bind_groups> m_groups{};
        std::array<uint32_t, dynamic_offset_count> m_offsets{};
        uint64_t m_offsets_version{1};
        std::array<uint8_t, push_constant_capacity> m_push{};
        uint64_t m_push_version{1};
        std::array<MTL::Buffer*, max_vertex_buffers> m_vertex_buffers{};
        std::array<size_t, max_vertex_buffers> m_vertex_offsets{};
        // What a stage has bound: each group's argument buffer, the versions
        // of the bytes at the offset-table and push-constant indices, and the
        // length of the push constants bound.
        struct stage_bindings
        {
            std::array<const std::byte*, max_bind_groups> groups{};
            uint64_t offsets_version{0};
            uint64_t push_version{0};
            uint32_t push_extent{0};
        };
        stage_bindings m_vertex_bound{};
        stage_bindings m_fragment_bound{};
        stage_bindings m_object_bound{};
        stage_bindings m_mesh_bound{};
        std::array<MTL::Buffer*, max_vertex_buffers> m_bound_vertex_buffers{};
        std::array<size_t, max_vertex_buffers> m_bound_vertex_offsets{};
        // The resources made resident in this encoder, with the stages and
        // usage they were made resident for.
        std::unordered_map<MTL::Resource*, std::pair<MTL::RenderStages, MTL::ResourceUsage>> m_resident;
        // The viewport and scissor the pass asks for, and the render state as
        // set on the encoder (unset before the first draw and after
        // invalidate_state).
        MTL::Viewport m_viewport{};
        MTL::ScissorRect m_scissor{};
        struct render_state
        {
            std::optional<MTL::Viewport> viewport;
            std::optional<MTL::ScissorRect> scissor;
            std::optional<MTL::DepthStencilState*> depth_stencil;
            std::optional<MTL::CullMode> cull;
            std::optional<MTL::Winding> winding;
            std::optional<MTL::TriangleFillMode> fill;
            std::optional<std::array<float, 3>> depth_bias;
        };
        render_state m_set{};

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
        std::array<const mtl_bind_group*, max_bind_groups> m_groups{};
        std::array<uint32_t, dynamic_offset_count> m_offsets{};
        uint64_t m_offsets_version{1};
        // What the encoder has bound: as for a render stage.
        std::array<const std::byte*, max_bind_groups> m_bound_groups{};
        uint64_t m_bound_offsets_version{0};
        bool m_bound_push{false};
        std::unordered_map<MTL::Resource*, MTL::ResourceUsage> m_resident;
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
        void build_bottom_level(acceleration_structure target, acceleration_structure_build_mode mode) override;
        void build_top_level(acceleration_structure target,
                             std::span<const acceleration_structure_instance> instances,
                             acceleration_structure_build_mode mode) override;
        void compact_acceleration_structure(acceleration_structure target, acceleration_structure source) override;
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
