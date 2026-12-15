// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wgpu_device.hpp
 * @brief The WebGPU backend's device (@c --backend webgpu): the RHI on webgpu.h, through Dawn's C++ wrapper.
 *
 * On the desktop it runs on native Dawn (cmake/webgpu.cmake), which renders through Vulkan, Direct3D 12 or Metal;
 * in the browser on emdawnwebgpu, Dawn's webgpu.h over the browser's WebGPU, where it differs as follows:
 *   - The page requests the adapter and the device before main() runs (cmake/web/webgpu.js), since the browser
 *     answers only once the page yields, and the device takes that one (@c alpha_webgpu_import_device). Its
 *     errors and its loss reach the log through @c alpha_webgpu_report_error.
 *   - The surface is the page's canvas, which the browser presents at the end of each animation frame.
 *   - Nothing waits inside a frame: @c read_buffer maps a copy of the buffer asynchronously and returns the bytes
 *     of the last copy that has mapped, a frame or more old (false until one has); @c read_texture reads nothing.
 *   - Every shader comes from the shader table, as WGSL: there is no Tint in the browser.
 * What it does differently from the other backends:
 *   - Every shader is WGSL (shader_target::wgsl): the shader table's, or Tint's translation of a variant's SPIR-V in
 *     a tools build, made by @ref wgsl_from_spirv, which also takes a SPIR-V module handed to the device. Its push
 *     constants become a uniform buffer at a reserved binding (rendering_engine/gpu/wgsl.hpp) that the device fills
 *     from a ring of per-draw data and binds with a dynamic offset.
 *   - A WebGPU bind group layout says more than the RHI's: a texture's sample type, a sampler's filtering, a
 *     storage buffer's access. The device makes the WebGPU layouts of a pipeline when a draw or dispatch first
 *     uses it with a given set of bind groups, from the pipeline's WGSL declarations and the formats and samplers
 *     the groups hold, and keeps a WebGPU pipeline and bind group for each such set.
 *   - WebGPU tracks hazards itself, so @c enter_states records nothing, as on Metal.
 *   - Memory is never mapped persistently: the upload ring and the push constants live in memory of the device's
 *     own, written to the GPU with @c Queue::WriteBuffer before each submit, which the queue orders before it.
 *   - Every WebGPU call is made on the main thread: a parallel pass's secondary encoders record their commands
 *     into a list, which the pass replays when it executes them, and pipelines compile when created.
 *   - Dawn's validation errors and a lost device reach the log as @c [ERR].
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include <rendering_engine/gpu/backend/handle_pool.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/sampler_cache.hpp>
#include <rendering_engine/gpu/wgsl.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    /** @brief The size of each slot of the push constant ring, the dynamic offset alignment WebGPU requires. */
    constexpr uint32_t push_constant_slot = 256;

    class wgpu_device final : public device
    {
    public:
        struct buffer_record
        {
            wgpu::Buffer buffer;
            size_t size{0};
            buffer_usage usage{0};
        };

        struct texture_record
        {
            wgpu::Texture texture;
            texture_descriptor descriptor;
            wgpu::TextureFormat format{wgpu::TextureFormat::Undefined};
            uint32_t mip_levels{1};
            uint32_t layers{1};
            // The view a bind group samples: every level and layer, in the
            // texture's dimension.
            wgpu::TextureView view;
            // The texture's own sampler, which a texture binding takes at its
            // sampler binding unless the bind group names another.
            sampler texture_sampler{};
        };

        struct sampler_record
        {
            wgpu::Sampler sampler;
            sampler_descriptor descriptor;
            // Made by the sampler cache, so freed with it.
            bool cached{false};
        };

        struct module_record
        {
            shader_stage stage{shader_stage::vertex};
            wgpu::ShaderModule module;
            std::vector<wgsl_binding> bindings;
            // Whether the module reads push constants, bound at
            // wgsl_push_constant_group / wgsl_push_constant_binding.
            bool push_constants{false};
        };

        struct pipeline_record
        {
            bool compute{false};
            pipeline_descriptor graphics;
            compute_pipeline_descriptor compute_descriptor;
            // The resources the pipeline's stages declare, with the stages
            // that use each.
            std::vector<std::pair<wgsl_binding, shader_stages>> declared;
            // The stages that read push constants.
            shader_stages push_constant_stages{0};
            // The number of bind groups the WebGPU pipeline layout has.
            uint32_t group_count{0};
            // The WebGPU pipelines made for each set of group layouts the
            // pipeline was used with, by the key of that set.
            std::unordered_map<std::string, wgpu::RenderPipeline> render_variants;
            std::unordered_map<std::string, wgpu::ComputePipeline> compute_variants;
        };

        struct bind_group_record
        {
            bind_group_descriptor descriptor;
            // The WebGPU bind groups made of it, by the key of their layout.
            std::unordered_map<std::string, wgpu::BindGroup> made;
        };

        struct attachment_record
        {
            texture tex{};
            wgpu::TextureView view;
            wgpu::TextureFormat format{wgpu::TextureFormat::Undefined};
        };

        struct render_target_record
        {
            render_target_descriptor descriptor;
            std::vector<attachment_record> color;
            attachment_record depth;
            bool has_depth{false};
            bool swapchain{false};
            std::vector<texture> owned;
        };

        /** @brief A resolved bind group layout: its WebGPU object and the key it is cached by. */
        struct resolved_layout
        {
            std::string key;
            wgpu::BindGroupLayout layout;
        };

        wgpu_device();
        ~wgpu_device() override;
        wgpu_device(const wgpu_device&) = delete;
        wgpu_device& operator=(const wgpu_device&) = delete;
        wgpu_device(wgpu_device&&) = delete;
        wgpu_device& operator=(wgpu_device&&) = delete;

        void configure(const device_options& options);

        void init(const surface_desc& surface, uint32_t frames_in_flight) override;
        void quit() override;
        texture_usage format_support(texture_format format) const override;
        shader_target shader_code_target() const noexcept override;
        buffer create_buffer(const buffer_descriptor& descriptor) override;
        texture create_texture(const texture_descriptor& descriptor) override;
        texture_memory_requirements texture_memory(const texture_descriptor& descriptor) override;
        memory_heap create_memory_heap(const memory_heap_descriptor& descriptor) override;
        memory_usage memory_stats() const override;
        void set_texture_anisotropy(float level) override;
        float texture_anisotropy() const noexcept override;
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
        void destroy(acceleration_structure handle) override;
        void destroy(memory_heap handle) override;
        using device::set_debug_name;
        void set_debug_name(buffer handle, const char* name) override;
        void set_debug_name(texture handle, const char* name) override;
        void write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset = 0) override;
        bool read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset = 0) override;
        upload_allocation allocate_upload(size_t size) override;
        buffer upload_buffer() const noexcept override;
        texture placeholder_texture(texture_dimension dimension) const noexcept override;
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
        display_encoding active_display_encoding() const override;
        display_capabilities query_display_capabilities() const override;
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

        // What the command encoders reach.
        const wgpu::Device& native() const noexcept
        {
            return m_device;
        }
        buffer_record* find_buffer(buffer handle)
        {
            return m_buffers.lookup(handle.id);
        }
        texture_record* find_texture(texture handle)
        {
            return m_textures.lookup(handle.id);
        }
        render_target_record* find_render_target(render_target handle);
        pipeline_record* find_pipeline(pipeline handle)
        {
            return m_pipelines.lookup(handle.id);
        }
        bind_group_record* find_bind_group(bind_group handle)
        {
            return m_bind_groups.lookup(handle.id);
        }

        /**
         * @brief Copies @p size bytes of push constants into a fresh slot of the ring and gives the slot's dynamic
         *        offset; false when the ring is full this submit.
         */
        bool push_constant_slot_for(const void* data, uint32_t size, uint32_t& offset);

        /**
         * @brief The WebGPU pipeline and bind groups for a draw (into attachments of @p formats) or a dispatch
         *        (@p formats null) of @p record with @p groups bound (one per group of its layout, invalid where
         *        none is bound) and its vertex buffers bound with @p vertex_strides (0 for the pipeline's own
         *        stride), made the first time this combination is used. Not valid when a group the pipeline
         *        reads is unbound or a WebGPU object could not be made.
         */
        struct resolved_draw
        {
            wgpu::RenderPipeline render;
            wgpu::ComputePipeline compute;
            std::array<wgpu::BindGroup, max_bind_groups> groups{};
            uint32_t group_count{0};
            bool valid{false};
        };
        resolved_draw resolve(pipeline_record& record,
                              const std::array<bind_group, max_bind_groups>& groups,
                              const attachment_formats* formats,
                              std::span<const uint32_t> vertex_strides);

        /** @brief The formats of the attachments of @p target, as a pipeline variant needs them. */
        attachment_formats target_formats(const render_target_record& target, bool use_depth) const;

        wgpu::TextureFormat swapchain_format() const noexcept
        {
            return m_surface_format;
        }

    private:
        // Creates the instance, the adapter and the device (and the surface,
        // with a window), waiting on each request.
        void create_device(const surface_desc& surface);
        void configure_surface();
        void acquire_swapchain_texture();
        // Writes the bytes the upload ring and the push constant ring took
        // since the last flush, before a submit.
        void flush_rings();
        sampler cached_sampler(const sampler_descriptor& descriptor);
        void upload_region(texture_record& record,
                           uint32_t mip_level,
                           uint32_t first_layer,
                           uint32_t x,
                           uint32_t y,
                           uint32_t z,
                           uint32_t width,
                           uint32_t height,
                           uint32_t depth_or_layers,
                           const void* data,
                           size_t size);
        bool wait(const wgpu::Future& future);
        // The device the page requested (cmake/web/webgpu.js), in the
        // browser, in place of create_device's adapter and device.
        void import_browser_device();
        // read_buffer in the browser, which cannot wait for a map.
        bool read_buffer_later(buffer buffer_handle,
                               const buffer_record& record,
                               size_t begin,
                               size_t length,
                               void* out,
                               size_t size,
                               size_t offset);
        // The WebGPU layout of group `group` of `record`, given the bind group
        // bound there (null for one the backend supplies: the push constants
        // alone, or an empty group).
        resolved_layout layout_for(const pipeline_record& record,
                                   uint32_t group,
                                   const bind_group_record* bound,
                                   const bind_group_layout_descriptor* engine_layout);
        wgpu::BindGroup bind_group_for(const resolved_layout& layout,
                                       uint32_t group,
                                       const bind_group_record* bound,
                                       const bind_group_layout_descriptor* engine_layout);
        wgpu::RenderPipeline make_render_pipeline(const pipeline_record& record,
                                                  const std::vector<wgpu::BindGroupLayout>& layouts,
                                                  const attachment_formats& formats,
                                                  std::span<const uint32_t> vertex_strides);
        wgpu::ComputePipeline make_compute_pipeline(const pipeline_record& record,
                                                    const std::vector<wgpu::BindGroupLayout>& layouts);
        void make_placeholders();
        void make_mipmap_pipeline();

        wgpu::Instance m_instance;
        wgpu::Adapter m_adapter;
        wgpu::Device m_device;
        wgpu::Queue m_queue;
        wgpu::Surface m_surface;
        wgpu::TextureFormat m_surface_format{wgpu::TextureFormat::Undefined};
        wgpu::PresentMode m_present_mode{wgpu::PresentMode::Fifo};
        bool m_float32_filterable{false};
        bool m_software_adapter{false};
        // The limits the device asks of its adapter (device_options::webgpu_limits).
        webgpu_tier m_tier{webgpu_tier::adapter};
        bool m_lost{false};
        // A read-back of a buffer in the browser (read_buffer): the bytes of
        // the last copy that mapped, from `begin` in the buffer, and whether
        // a copy is mapping.
        struct browser_readback
        {
            std::vector<std::byte> bytes;
            size_t begin{0};
            bool in_flight{false};
        };
        std::unordered_map<uint64_t, std::shared_ptr<browser_readback>> m_readbacks;
        uint32_t m_width{0};
        uint32_t m_height{0};
        bool m_vsync{false};
        uint32_t m_frames_in_flight{2};
        uint32_t m_frame_slot{0};
        float m_anisotropy{1.0f};

        handle_pool<buffer_record> m_buffers;
        handle_pool<texture_record> m_textures;
        handle_pool<sampler_record> m_samplers;
        handle_pool<module_record> m_modules;
        handle_pool<bind_group_layout_descriptor> m_layouts;
        handle_pool<pipeline_record> m_pipelines;
        handle_pool<bind_group_record> m_bind_groups;
        handle_pool<render_target_record> m_render_targets;
        sampler_cache m_sampler_cache;
        std::unordered_map<std::string, wgpu::BindGroupLayout> m_layout_cache;
        // The bind groups the backend supplies for a group a pipeline has and
        // the engine binds nothing at: the push constants alone, or nothing.
        std::unordered_map<std::string, wgpu::BindGroup> m_supplied_groups;

        // The swapchain as a render target, and this frame's texture.
        render_target m_swapchain_target{};
        wgpu::Texture m_swapchain_texture;
        bool m_swapchain_acquired{false};

        // The upload ring: device-side buffer, the memory the engine writes,
        // and where this frame's slices start. The engine may fill a slice
        // after another encoder's submit, so each submit writes every slice
        // the frame took.
        buffer m_upload_buffer{};
        std::vector<std::byte> m_upload_memory;
        size_t m_upload_cursor{0};
        size_t m_upload_frame_begin{0};
        bool m_upload_wrapped{false};

        // The push constant ring, filled from the start every frame, and how
        // much of it was written to the GPU.
        wgpu::Buffer m_push_buffer;
        std::vector<std::byte> m_push_memory;
        size_t m_push_cursor{0};
        size_t m_push_flushed{0};

        std::array<texture, 4> m_placeholders{};
        wgpu::BindGroupLayout m_mipmap_layout;
        wgpu::Sampler m_mipmap_sampler;
        std::unordered_map<uint32_t, wgpu::RenderPipeline> m_mipmap_pipelines;
        wgpu::ShaderModule m_mipmap_module;
        pipeline_compile_stats m_compile_stats{};
    };
} // namespace rendering_engine::gpu::backend::webgpu
