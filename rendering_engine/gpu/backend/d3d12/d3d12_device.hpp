// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device.hpp
 * @brief @c d3d12_device: the Direct3D 12 implementation of
 *        @ref rendering_engine::gpu::device.
 *
 * Internal to the backend; @c create_device builds it for
 * @c backend_type::d3d12. It is a facade over one component per
 * responsibility, as the Vulkan device is: the DXGI factory and adapter,
 * the @c ID3D12Device and its direct queue, the debug layer's message
 * pump (@c d3d12_debug.hpp), the frames in flight (@c d3d12_frame.hpp),
 * the CPU descriptor heaps (@c d3d12_descriptor_heap.hpp) and the
 * swapchain (@c d3d12_swapchain.hpp), with the resource tables
 * (@c d3d12_resources.hpp) as its members.
 *
 * Bring-up picks the adapter (the highest-performance hardware adapter
 * with feature level 11.0, or WARP when @c device_options::software_adapter
 * asks for it), turns the debug layer on first when
 * @c device_options::debug_layer asks for it, and creates the swapchain
 * for the window's @c HWND (@c surface_desc::native_handle).
 *
 * What is recorded so far: every render pass over the swapchain opens
 * with its clears on the window's buffers, and a frame that touched them
 * presents. Resources are created as records behind valid handles, a
 * buffer with a CPU copy of its contents; pipelines, bind groups and
 * draws, compute and copies are accepted and record nothing, which the
 * device says once, at bring-up.
 *
 * Device removal is handled as the Vulkan backend handles device loss:
 * the first call that reports it logs a fatal line with the removal
 * reason, nothing is submitted afterwards, and the next @c end_frame
 * throws, once.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_debug.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_descriptor_heap.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_resources.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_swapchain.hpp>
#include <rendering_engine/gpu/backend/handle_pool.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/upload_ring.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_device final : public device
    {
    public:
        explicit d3d12_device(const device_options& options);
        ~d3d12_device() override;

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
        texture render_target_color_texture(render_target handle, uint32_t index = 0) override;
        texture render_target_depth_texture(render_target handle) override;

        bool resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks) override;

        uint32_t frames_in_flight() const noexcept override;
        uint32_t frame_slot() const noexcept override;
        void begin_frame() override;
        void end_frame() override;

        std::unique_ptr<command_encoder> create_command_encoder() override;
        void submit(std::unique_ptr<command_encoder> encoder) override;

        std::unique_ptr<overlay_renderer> create_overlay_renderer() override;

        // -- Backend-internal -------------------------------------------

        ID3D12Device* native() const noexcept
        {
            return m_device.Get();
        }

        d3d12_frame& frame() noexcept
        {
            return m_frame;
        }

        d3d12_swapchain& swapchain() noexcept
        {
            return m_swapchain;
        }

        const d3d12_render_target* lookup_render_target(render_target handle) const;

        /** @brief Whether the device was removed; nothing is submitted once it has been. */
        bool device_removed() const noexcept
        {
            return m_removed;
        }

        /**
         * @brief Records a failed @p result of @p what: a removed device is
         *        logged once, fatally, with the reason the device gives;
         *        anything else is an error. @return Whether it succeeded.
         */
        bool check(HRESULT result, const char* what);

        /** @brief Notes that a list submitted this frame wrote the swapchain's current buffer. */
        void note_swapchain_written() noexcept
        {
            m_swapchain_written = true;
        }

    private:
        bool create_adapter(bool debug_layer);
        bool create_device();
        void query_capabilities();
        void note_device_removed(const char* what);

        device_options m_options;
        bool m_initialised{false};

        com_ptr<IDXGIFactory4> m_factory;
        com_ptr<IDXGIAdapter1> m_adapter;
        com_ptr<ID3D12Device> m_device;
        com_ptr<ID3D12CommandQueue> m_queue;
        std::string m_adapter_name;
        bool m_software_adapter{false};
        bool m_tearing_supported{false};

        d3d12_message_pump m_messages;
        d3d12_frame m_frame;
        d3d12_cpu_descriptor_heap m_rtv_heap;
        d3d12_cpu_descriptor_heap m_dsv_heap;
        d3d12_swapchain m_swapchain;
        render_target m_swapchain_target{};
        bool m_swapchain_written{false};

        bool m_removed{false};
        bool m_removed_thrown{false};

        handle_pool<d3d12_buffer> m_buffers;
        handle_pool<d3d12_texture> m_textures;
        handle_pool<d3d12_sampler> m_samplers;
        handle_pool<d3d12_shader_module> m_shader_modules;
        handle_pool<d3d12_bind_group_layout> m_bind_group_layouts;
        handle_pool<d3d12_pipeline> m_pipelines;
        handle_pool<d3d12_bind_group> m_bind_groups;
        handle_pool<d3d12_query_set> m_query_sets;
        handle_pool<d3d12_memory_heap> m_memory_heaps;
        handle_pool<d3d12_render_target> m_render_targets;

        std::mutex m_upload_mutex;
        upload_ring m_upload_ring;
        buffer m_upload_buffer{};
        std::byte* m_upload_data{nullptr};
        bool m_upload_full_logged{false};
    };
} // namespace rendering_engine::gpu::backend::d3d12
