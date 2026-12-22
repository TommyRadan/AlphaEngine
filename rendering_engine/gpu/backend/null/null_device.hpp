// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file null_device.hpp
 * @brief A GPU device that creates nothing on a GPU: the null backend
 *        (@c backend_type::null), which a headless engine runs on and the
 *        unit tests build material templates, materials and passes on.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>

namespace rendering_engine::gpu::backend::null
{
    /**
     * @brief A @c gpu::device with no GPU behind it.
     *
     * Every create call hands out a new handle, a buffer keeps the bytes
     * written into it, and a sampler and a bind group keep the descriptors
     * they were created from (@ref find_sampler, @ref find_bind_group). A
     * pipeline is checked as the Vulkan backend checks it, against what its
     * shaders' SPIR-V binds (@c gpu::check_pipeline_bindings): one whose
     * layouts do not hold its shaders' resources is not created, and the
     * mismatch is kept in @ref pipeline_errors. Nothing is drawn: a command
     * encoder, a swapchain or an overlay renderer is never made. The device
     * reports no optional feature, so a template on it does not draw by
     * index.
     *
     * With @ref set_runs_compute, it stands in for a device that computes:
     * a command encoder records compute passes, counting their dispatches,
     * and a texture reads back as zeros, so work that dispatches and reads
     * its results (a lighting bake) runs through to its end, with every
     * result zero.
     */
    class null_device final : public rendering_engine::gpu::device
    {
    public:
        null_device();
        ~null_device() override;

        null_device(const null_device&) = delete;
        null_device& operator=(const null_device&) = delete;
        null_device(null_device&&) = delete;
        null_device& operator=(null_device&&) = delete;

        /** @brief The descriptor of the live pipeline @p handle, or null. */
        const rendering_engine::gpu::pipeline_descriptor* find_pipeline(rendering_engine::gpu::pipeline handle) const;

        /** @brief The live pipelines, compute ones included. */
        std::size_t pipeline_count() const noexcept
        {
            return m_pipelines.size() + m_compute_pipelines.size();
        }

        /** @brief Why each pipeline that was refused was refused, in order. */
        const std::vector<std::string>& pipeline_errors() const noexcept
        {
            return m_pipeline_errors;
        }

        /**
         * @brief Whether the device reports compute, a command encoder
         *        records compute passes and a texture reads back as zeros (off
         *        by default: no compute, no encoder and no readback).
         */
        void set_runs_compute(bool runs) noexcept
        {
            m_runs_compute = runs;
            m_features.compute = runs;
        }

        /** @brief Whether the device reports ray queries (off by default). */
        void set_ray_queries(bool queries) noexcept
        {
            m_features.ray_query = queries;
        }

        /** @brief Whether the device reports mesh shaders (off by default). */
        void set_mesh_shaders(bool meshes) noexcept
        {
            m_features.mesh_shader = meshes;
        }

        /**
         * @brief Whether the device asks for its shaders' code, SPIR-V, and holds every pipeline to what that code
         *        binds (on by default where the build has the shader compiler, as the unit tests build on it), or
         *        for none (@c gpu::shader_target::none): a headless engine's device, which runs no shader, needs
         *        neither the shader compiler nor a precompiled variant.
         */
        void set_compiles_shaders(bool compiles) noexcept
        {
            m_compiles_shaders = compiles;
        }

        rendering_engine::gpu::shader_target shader_code_target() const noexcept override
        {
            return m_compiles_shaders ? rendering_engine::gpu::shader_target::spirv
                                      : rendering_engine::gpu::shader_target::none;
        }

        /**
         * @brief Replaces the limits the device reports, which every
         *        pipeline it makes is held to (its per-stage bindings,
         *        pipeline_limits.hpp); a unit test's way to a tighter device.
         */
        void set_limits(const gpu::device_limits& limits) noexcept
        {
            m_limits = limits;
        }

        /** @brief Whether the device reports indirect draws (off by default). */
        void set_draws_indirect(bool draws) noexcept
        {
            m_features.indirect_draw = draws;
        }

        /** @brief The compute dispatches recorded since the device was made. */
        std::size_t dispatch_count() const noexcept
        {
            return m_dispatches;
        }

        /** @brief The command encoders submitted since the device was made. */
        std::size_t submit_count() const noexcept
        {
            return m_submits;
        }

        /** @brief The live textures. */
        std::size_t texture_count() const noexcept
        {
            return m_textures.size();
        }

        /** @brief The defining layout of the live bind-group layout @p handle, or null. */
        const rendering_engine::gpu::bind_group_layout_descriptor*
        find_layout(rendering_engine::gpu::bind_group_layout handle) const;

        /** @brief The descriptor the live sampler @p handle was created from, or null. */
        const rendering_engine::gpu::sampler_descriptor* find_sampler(rendering_engine::gpu::sampler handle) const;

        /** @brief The live samplers. */
        std::size_t sampler_count() const noexcept
        {
            return m_samplers.size();
        }

        /** @brief The descriptor the live bind group @p handle was created from, or null. */
        const rendering_engine::gpu::bind_group_descriptor*
        find_bind_group(rendering_engine::gpu::bind_group handle) const;

        void init(const rendering_engine::gpu::surface_desc& surface, uint32_t frames_in_flight) override;
        void quit() override;
        rendering_engine::gpu::texture_usage
        format_support(rendering_engine::gpu::texture_format format) const override;

        rendering_engine::gpu::buffer
        create_buffer(const rendering_engine::gpu::buffer_descriptor& descriptor) override;
        rendering_engine::gpu::texture
        create_texture(const rendering_engine::gpu::texture_descriptor& descriptor) override;
        rendering_engine::gpu::texture_memory_requirements
        texture_memory(const rendering_engine::gpu::texture_descriptor& descriptor) override;
        rendering_engine::gpu::memory_heap
        create_memory_heap(const rendering_engine::gpu::memory_heap_descriptor& descriptor) override;
        rendering_engine::gpu::memory_usage memory_stats() const override;
        void set_texture_anisotropy(float level) override;
        float texture_anisotropy() const noexcept override;
        rendering_engine::gpu::sampler
        create_sampler(const rendering_engine::gpu::sampler_descriptor& descriptor) override;
        rendering_engine::gpu::shader_module
        create_shader_module(const rendering_engine::gpu::shader_module_descriptor& descriptor) override;
        rendering_engine::gpu::bind_group_layout
        create_bind_group_layout(const rendering_engine::gpu::bind_group_layout_descriptor& descriptor) override;
        rendering_engine::gpu::pipeline
        create_pipeline(const rendering_engine::gpu::pipeline_descriptor& descriptor) override;
        rendering_engine::gpu::pipeline
        create_compute_pipeline(const rendering_engine::gpu::compute_pipeline_descriptor& descriptor) override;
        void prewarm_attachment_formats(const rendering_engine::gpu::attachment_formats& formats) override;
        void set_pipeline_compile_jobs(core::job_pool* jobs) override;
        rendering_engine::gpu::pipeline_compile_stats compile_stats() const override;
        rendering_engine::gpu::bind_group
        create_bind_group(const rendering_engine::gpu::bind_group_descriptor& descriptor) override;
        rendering_engine::gpu::query_set
        create_query_set(const rendering_engine::gpu::query_set_descriptor& descriptor) override;

        void destroy(rendering_engine::gpu::buffer handle) override;
        void destroy(rendering_engine::gpu::texture handle) override;
        void destroy(rendering_engine::gpu::sampler handle) override;
        void destroy(rendering_engine::gpu::shader_module handle) override;
        void destroy(rendering_engine::gpu::bind_group_layout handle) override;
        void destroy(rendering_engine::gpu::pipeline handle) override;
        void destroy(rendering_engine::gpu::bind_group handle) override;
        void destroy(rendering_engine::gpu::query_set handle) override;
        void destroy(rendering_engine::gpu::acceleration_structure /*handle*/) override {}
        void destroy(rendering_engine::gpu::memory_heap handle) override;

        void write_buffer(rendering_engine::gpu::buffer buffer_handle,
                          const void* data,
                          size_t size,
                          size_t offset = 0) override;
        bool
        read_buffer(rendering_engine::gpu::buffer buffer_handle, void* out, size_t size, size_t offset = 0) override;
        rendering_engine::gpu::upload_allocation allocate_upload(size_t size) override;
        rendering_engine::gpu::buffer upload_buffer() const noexcept override;

        void write_texture(rendering_engine::gpu::texture texture_handle, const void* data, size_t size) override;
        bool write_texture_region(rendering_engine::gpu::texture texture_handle,
                                  const rendering_engine::gpu::texture_write_region& region,
                                  const void* data,
                                  size_t size) override;
        bool read_texture(rendering_engine::gpu::texture texture_handle,
                          const rendering_engine::gpu::texture_copy_region& region,
                          void* out,
                          size_t size) override;
        void write_texture_3d(rendering_engine::gpu::texture texture_handle, const void* data, size_t size) override;
        void write_cube_face(rendering_engine::gpu::texture texture_handle,
                             rendering_engine::gpu::cube_face face,
                             const void* data,
                             size_t size) override;
        void generate_mipmaps(rendering_engine::gpu::texture texture_handle) override;

        rendering_engine::gpu::render_target swapchain_target() override;
        void resize_swapchain(uint32_t width, uint32_t height) override;
        bool swapchain_suspended() const override;
        bool swapchain_encodes_srgb() const override;
        rendering_engine::gpu::display_encoding active_display_encoding() const override;
        rendering_engine::gpu::display_capabilities query_display_capabilities() const override;
        rendering_engine::gpu::render_target
        create_render_target(const rendering_engine::gpu::render_target_descriptor& descriptor) override;
        void destroy(rendering_engine::gpu::render_target handle) override;
        rendering_engine::gpu::texture render_target_color_texture(rendering_engine::gpu::render_target handle,
                                                                   uint32_t index = 0) override;
        rendering_engine::gpu::texture
        render_target_depth_texture(rendering_engine::gpu::render_target handle) override;

        bool resolve_queries(rendering_engine::gpu::query_set set,
                             uint32_t first,
                             uint32_t count,
                             uint64_t* out_ticks) override;

        uint32_t frames_in_flight() const noexcept override;
        uint32_t frame_slot() const noexcept override;
        void begin_frame() override;
        void end_frame() override;

        std::unique_ptr<rendering_engine::gpu::command_encoder> create_command_encoder() override;
        void submit(std::unique_ptr<rendering_engine::gpu::command_encoder> encoder) override;

    private:
        struct module_record
        {
            rendering_engine::gpu::shader_stage stage{rendering_engine::gpu::shader_stage::vertex};
            std::optional<rendering_engine::gpu::shader_reflection> reflection;
        };

        // A new handle id; ids are never reused, as a backend's generations keep them apart.
        uint64_t next_id() noexcept
        {
            return ++m_last_id;
        }

        // Every binding mismatch between @p layouts and the modules @p stages name, one per line.
        std::string binding_mismatches(const std::vector<rendering_engine::gpu::bind_group_layout>& layouts,
                                       const std::vector<rendering_engine::gpu::shader_module>& stages,
                                       const std::vector<rendering_engine::gpu::push_constant_range>& ranges) const;

        uint64_t m_last_id{0};
        std::map<uint64_t, std::vector<std::byte>> m_buffers;
        std::map<uint64_t, module_record> m_modules;
        std::map<uint64_t, rendering_engine::gpu::bind_group_layout_descriptor> m_layouts;
        std::map<uint64_t, rendering_engine::gpu::pipeline_descriptor> m_pipelines;
        std::vector<std::string> m_pipeline_errors;
        std::map<uint64_t, rendering_engine::gpu::texture_descriptor> m_textures;
        std::map<uint64_t, rendering_engine::gpu::sampler_descriptor> m_samplers;
        std::map<uint64_t, rendering_engine::gpu::bind_group_descriptor> m_bind_groups;
        float m_texture_anisotropy{1.0f};
        std::set<uint64_t> m_compute_pipelines;
        bool m_runs_compute{false};
        bool m_compiles_shaders{gpu::has_shader_compiler};
        std::size_t m_dispatches{0};
        std::size_t m_submits{0};
        rendering_engine::gpu::buffer m_upload_buffer{};
        std::size_t m_upload_cursor{0};
    };
} // namespace rendering_engine::gpu::backend::null
