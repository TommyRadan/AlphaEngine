// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file distance_field_debug_pass.hpp
 * @brief A debug view of the global distance field over the tonemapped
 *        image, in tools builds.
 */

#pragma once

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /** @brief Floats of the debug view's block: a mat4, the eye and the field's levels. */
    inline constexpr std::size_t distance_field_debug_param_floats = 16 + 4 + global_distance_field_param_floats;

    /**
     * @brief The global distance field as the camera sees it: each pixel's
     *        ray sphere-traced through the field from the camera
     *        (@c shaders/passes/distance_field_debug.hlsl), a hit shaded by
     *        the field's gradient and tinted by the level that answered,
     *        drawn over the tonemapped image; a pixel whose ray leaves the
     *        clipmap or reaches no surface keeps the image.
     *
     * Registered after the tonemap in tools builds, disabled until
     * @c graphics_settings::distance_field_debug (@c --distance-field-debug)
     * or a tool turns it on; it draws nothing on a frame without the global
     * field (@c graphics_settings::distance_fields).
     */
    struct distance_field_debug_pass : pass
    {
        explicit distance_field_debug_pass(gpu::device& device);
        ~distance_field_debug_pass() override;

        distance_field_debug_pass(const distance_field_debug_pass&) = delete;
        distance_field_debug_pass& operator=(const distance_field_debug_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::distance_field_debug;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::global_distance_field);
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
        // The group over the field's levels, made with the first frame that
        // has them.
        gpu::bind_group m_group{};
        gpu::texture m_bound_level{};

        bool m_draws{false};
        gpu::render_target m_target{};
        uint32_t m_offset{0};
    };
} // namespace rendering_engine
