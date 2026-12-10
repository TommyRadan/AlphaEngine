// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_cache_debug_pass.hpp
 * @brief The surface cache's radiance atlas drawn over the tonemapped image,
 *        for a look at what the cache captured and how it is lit.
 */

#pragma once

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Draws the radiance atlas (@c surface_cache::radiance_texture)
     *        into a square at the image's corner, half its shorter side
     *        across (@c shaders/passes/surface_cache_debug.hlsl).
     *
     * Registered after the tonemap in tools builds, disabled until
     * @c graphics_settings::surface_cache_debug (@c --surface-cache-debug)
     * or a tool turns it on; it draws nothing on a frame without the
     * surface cache (@c graphics_settings::global_illumination @c dynamic).
     */
    struct surface_cache_debug_pass : pass
    {
        explicit surface_cache_debug_pass(gpu::device& device);
        ~surface_cache_debug_pass() override;

        surface_cache_debug_pass(const surface_cache_debug_pass&) = delete;
        surface_cache_debug_pass& operator=(const surface_cache_debug_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::surface_cache_debug;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::surface_cache);
            io.read(frame_resources::ldr_color);
            io.write(frame_resources::ldr_color);
        }

    private:
        gpu::device* m_device{nullptr};
        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        gpu::bind_group m_group{};
        gpu::texture m_bound{};

        bool m_draws{false};
        gpu::render_target m_target{};
        int m_size{0};
    };
} // namespace rendering_engine
