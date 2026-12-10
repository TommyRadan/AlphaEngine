// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/variable_rate_shading.hpp>

namespace rendering_engine
{
    /**
     * @brief Variable-rate shading: classifies each tile of the frame's
     *        image into the rate the scene pass's opaque queue shades it at
     *        the next frame (rendering_engine/variable_rate_shading.hpp).
     *
     * Runs in the post stage after the velocity pass, while
     * @c graphics_settings::variable_rate_shading is on and the device reads
     * a shading rate image (@c gpu::device_features::shading_rate_image):
     * a compute dispatch of one workgroup per tile of the device's
     * @c shading_rate_tile_size over the HDR image the scene drew
     * (@ref frame_resources::scene_color) and its motion vectors where the
     * velocity pass drew them (@ref frame_resources::velocity)
     * (@c shaders/passes/variable_rate_shading.hlsl), ORing each tile's
     * rate into a buffer of four texels a word, which it then copies into
     * the view's @c r8_uint shading rate image. The scene pass reads the
     * image the view's last frame wrote (@ref rate_image) as its
     * @c render_pass_descriptor::shading_rate_image, which its opaque,
     * not alpha-tested draws take their rate from; its other draws, and
     * every other pass, shade at full rate.
     *
     * The image lags the frame by one, as FidelityFX's does: it is the
     * previous frame's picture that is measured. A view whose size changed
     * shades at full rate until it is classified again.
     */
    struct variable_rate_shading_pass : pass
    {
        /** @brief The pass over @p device with the thresholds @p settings, on devices with the feature. */
        variable_rate_shading_pass(gpu::device& device, const vrs_classification& settings);
        ~variable_rate_shading_pass() override;

        variable_rate_shading_pass(const variable_rate_shading_pass&) = delete;
        variable_rate_shading_pass& operator=(const variable_rate_shading_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::variable_rate_shading;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::velocity);
            // What it writes is the view's own image, which the scene pass
            // reads the next frame, out of the graph's sight.
            io.side_effects();
        }

        /** @brief Whether the device and the pass can classify: a shading rate image and its pipeline. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /**
         * @brief The shading rate image the view @p ctx renders last
         *        classified, for the scene pass; a null handle before the
         *        view's first classification or after its size changed.
         */
        gpu::texture rate_image(const frame_context& ctx) const;

        /**
         * @brief The buffer of the view @p ctx's rates, four texels a word,
         *        and its width in tiles, for the overlay; a null handle
         *        where @ref rate_image has none.
         */
        gpu::buffer rate_buffer(const frame_context& ctx, uint32_t& tiles_x) const;

    private:
        struct view_state;

        const view_state* current_state(const frame_context& ctx) const;

        gpu::device* m_device{nullptr};
        vrs_classification m_settings{};
        uint32_t m_tile{0};
        bool m_supported{false};
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        // A 1x1 motion vector of no motion, bound while the velocity pass
        // drew none.
        gpu::texture m_still{};

        // What prepare() picked for record().
        view_state* m_state{nullptr};
        uint32_t m_params_offset{0};
        bool m_runs{false};
    };

    /**
     * @brief The tools' overlay of the variable shading rates: each pixel of
     *        the tonemapped image tinted by the rate of its tile as the
     *        classification last wrote it, clear at full rate, yellow, orange
     *        and red as it coarsens (@ref vrs_overlay_color,
     *        @c shaders/passes/variable_rate_shading_overlay.hlsl).
     *
     * Registered in tools builds after the tonemap, drawing while
     * @c graphics_settings::variable_rate_shading_overlay is on and the
     * classification ran.
     */
    struct variable_rate_shading_overlay_pass : pass
    {
        variable_rate_shading_overlay_pass(gpu::device& device, const variable_rate_shading_pass& rates);
        ~variable_rate_shading_overlay_pass() override;

        variable_rate_shading_overlay_pass(const variable_rate_shading_overlay_pass&) = delete;
        variable_rate_shading_overlay_pass& operator=(const variable_rate_shading_overlay_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::variable_rate_shading_overlay;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::ldr_color);
            io.write(frame_resources::ldr_color);
        }

    private:
        gpu::device* m_device{nullptr};
        const variable_rate_shading_pass* m_rates{nullptr};
        uint32_t m_tile{0};
        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        gpu::render_target m_target{};
        gpu::bind_group m_group{};
        uint32_t m_params_offset{0};
        bool m_draws{false};
    };
} // namespace rendering_engine
