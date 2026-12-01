// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_device.hpp
 * @brief @c mtl_device — the Metal implementation of @ref rendering_engine::gpu::device.
 *
 * Built on Apple's metal-cpp, so no Objective-C reaches the engine. The
 * device brings up the system default @c MTL::Device and one
 * @c MTL::CommandQueue, presents through the @c CAMetalLayer of the
 * window's Metal view (@ref surface_desc::create_metal_view), and keeps
 * @ref frames_in_flight frames queued at once.
 *
 * @section mtl_frames Frames and deferred destruction
 *
 * A frame's work is every command buffer committed from its
 * @c begin_frame up to the next one, start-up and between-frame work
 * included; the queue runs them in order, so waiting for the frame's
 * last command buffer waits for all of it. @c begin_frame waits for the
 * frame that last used the slot it is about to record into, then
 * releases what was destroyed while that frame (or an earlier one) could
 * still read it. A destroyed Metal object is stamped with the number of
 * the frame being recorded (or the last one, between frames) and kept
 * until that frame has completed.
 *
 * @section mtl_states Resource states
 *
 * Metal tracks hazards itself for resources created with the default
 * hazard-tracking mode, which every resource of this backend uses, so
 * the states the frame graph declares (@c command_encoder::enter_states)
 * need no barrier here and the encoder accepts and drops them.
 *
 * @section mtl_stage Coverage
 *
 * The device covers the frame: the layer, the drawable, frames in flight,
 * the upload ring and buffers in shared memory, and the render passes
 * over the swapchain, which clear and present. Every other resource is a
 * handle the device keeps the description of, and the draws, dispatches
 * and copies recorded against them are accepted and dropped, so the
 * whole renderer runs on it and the window shows the swapchain's clear.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include <rendering_engine/gpu/backend/handle_pool.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/upload_ring.hpp>

namespace MTL
{
    class Buffer;
    class CommandBuffer;
    class CommandQueue;
    class Device;
    class Texture;
} // namespace MTL

namespace CA
{
    class MetalDrawable;
    class MetalLayer;
} // namespace CA

namespace NS
{
    class Object;
} // namespace NS

namespace rendering_engine::gpu::backend::metal
{
    struct mtl_buffer
    {
        MTL::Buffer* buffer{nullptr};
        size_t size{0};
        buffer_usage usage{0};
        buffer_usage_hint hint{buffer_usage_hint::static_data};
    };

    struct mtl_texture
    {
        texture_descriptor descriptor{};
    };

    struct mtl_render_target
    {
        render_target_descriptor descriptor{};
        // The window's drawable, which the device acquires per frame.
        bool swapchain{false};
        // The textures of the allocated attachments, released with the target.
        std::vector<texture> owned;
    };

    struct mtl_sampler
    {
        sampler_descriptor descriptor{};
    };

    struct mtl_shader_module
    {
        shader_stage stage{shader_stage::vertex};
    };

    struct mtl_bind_group_layout
    {
        std::vector<bind_group_layout_entry> entries;
    };

    struct mtl_pipeline
    {
        bool compute{false};
    };

    struct mtl_bind_group
    {
        bind_group_layout layout{};
    };

    struct mtl_query_set
    {
        uint32_t count{0};
    };

    struct mtl_memory_heap
    {
        uint64_t size{0};
    };

    class mtl_device final : public device
    {
    public:
        mtl_device();
        ~mtl_device() override;

        mtl_device(const mtl_device&) = delete;
        mtl_device& operator=(const mtl_device&) = delete;

        void init(const surface_desc& surface, uint32_t frames_in_flight) override;
        void quit() override;

        texture_usage format_support(texture_format format) const override;

        buffer create_buffer(const buffer_descriptor& descriptor) override;
        texture create_texture(const texture_descriptor& descriptor) override;
        texture_memory_requirements texture_memory(const texture_descriptor& descriptor) override;
        memory_heap create_memory_heap(const memory_heap_descriptor& descriptor) override;
        memory_usage memory_stats() const override;
        void set_texture_anisotropy(float level) override;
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

        void set_debug_name(buffer handle, const char* name) override;

        void write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset) override;
        bool read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset) override;
        upload_allocation allocate_upload(size_t size) override;
        buffer upload_buffer() const noexcept override;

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
        void resize_swapchain(uint32_t width, uint32_t height) override;
        bool swapchain_suspended() const override;
        bool swapchain_encodes_srgb() const override;
        render_target create_render_target(const render_target_descriptor& descriptor) override;
        void destroy(render_target handle) override;
        texture render_target_color_texture(render_target handle, uint32_t index) override;
        texture render_target_depth_texture(render_target handle) override;

        bool resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks) override;

        uint32_t frames_in_flight() const noexcept override;
        uint32_t frame_slot() const noexcept override;
        void begin_frame() override;
        void end_frame() override;

        std::unique_ptr<command_encoder> create_command_encoder() override;
        void submit(std::unique_ptr<command_encoder> encoder) override;

        std::unique_ptr<overlay_renderer> create_overlay_renderer() override;

        // -- Backend-internal, for the encoders --------------------------

        MTL::Device* native_device() const noexcept
        {
            return m_device;
        }

        MTL::CommandQueue* queue() const noexcept
        {
            return m_queue;
        }

        // Whether @p handle is the swapchain target.
        bool is_swapchain(render_target handle) const noexcept
        {
            return handle.valid() && handle == m_swapchain_target;
        }

        // The texture of this frame's drawable, acquired on the first
        // call of the frame; null while the swapchain is suspended or no
        // drawable could be had (the pass then records nothing).
        MTL::Texture* acquire_drawable();

        // The depth plane of the swapchain target.
        MTL::Texture* swapchain_depth() const noexcept
        {
            return m_swapchain_depth;
        }

        // Commit @p command_buffer (owned by the caller, which releases it
        // afterwards) as part of the current frame's work.
        void commit(MTL::CommandBuffer* command_buffer);

        // Release @p object once every frame that could still use it has
        // completed.
        void release_deferred(NS::Object* object);

        // Counts a render pass opened on @p target in the frame's
        // statistics; false, counting nothing, for a target that is not
        // live.
        bool note_render_pass_opened(render_target target);

        // Adds draws to the frame's statistics.
        void note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices);

        bool debug_labels() const noexcept
        {
            return m_features.debug_labels;
        }

    private:
        // What the frame recorded, logged for the first frames.
        struct frame_stats
        {
            uint32_t passes_offscreen{0};
            uint32_t passes_swapchain{0};
            uint32_t draws{0};
            uint32_t draws_indexed{0};
            uint32_t vertices{0};
            uint32_t indices{0};
        };

        // The frames whose statistics are logged, as the Vulkan backend logs
        // its first ones, so the two can be compared.
        static constexpr uint64_t k_diagnostic_frames = 3;

        struct garbage
        {
            uint64_t frame{0};
            NS::Object* object{nullptr};
        };

        void create_swapchain_depth();
        void release_completed(uint64_t completed_frame);
        void wait_idle();

        MTL::Device* m_device{nullptr};
        MTL::CommandQueue* m_queue{nullptr};

        // The window's Metal view and its layer, which the view owns.
        surface_desc m_surface{};
        void* m_view{nullptr};
        CA::MetalLayer* m_layer{nullptr};
        uint32_t m_width{0};
        uint32_t m_height{0};
        MTL::Texture* m_swapchain_depth{nullptr};
        render_target m_swapchain_target{};
        // The drawable acquired this frame, retained until it is presented.
        CA::MetalDrawable* m_drawable{nullptr};

        uint32_t m_frames_in_flight{1};
        uint32_t m_frame_slot{0};
        // Frames begun so far; frame n records into slot n % m_frames_in_flight.
        uint64_t m_frame_number{0};
        bool m_frame_open{false};
        frame_stats m_frame_stats{};
        std::mutex m_stats_mutex;
        // The last command buffer committed, retained, and for each slot the
        // last command buffer of the frame that last recorded into it.
        MTL::CommandBuffer* m_last_committed{nullptr};
        std::array<MTL::CommandBuffer*, max_frames_in_flight> m_slot_last{};
        std::array<uint64_t, max_frames_in_flight> m_slot_frame{};
        std::vector<garbage> m_garbage;

        // The per-frame upload buffer (@ref allocate_upload).
        buffer m_upload_buffer{};
        std::byte* m_upload_mapped{nullptr};
        upload_ring m_upload_ring;
        std::mutex m_upload_mutex;

        handle_pool<mtl_buffer> m_buffers;
        // The bytes of the live buffers, by @ref buffer_memory_category.
        uint64_t m_mesh_bytes{0};
        uint64_t m_buffer_bytes{0};
        handle_pool<mtl_texture> m_textures;
        handle_pool<mtl_render_target> m_render_targets;
        handle_pool<mtl_sampler> m_samplers;
        handle_pool<mtl_shader_module> m_shader_modules;
        handle_pool<mtl_bind_group_layout> m_bind_group_layouts;
        handle_pool<mtl_pipeline> m_pipelines;
        handle_pool<mtl_bind_group> m_bind_groups;
        handle_pool<mtl_query_set> m_query_sets;
        handle_pool<mtl_memory_heap> m_memory_heaps;

        float m_anisotropy{1.0f};
        bool m_initialized{false};
    };
} // namespace rendering_engine::gpu::backend::metal
