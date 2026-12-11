// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fsr3_frame_generator.hpp
 * @brief AMD FidelityFX FSR 3's frame interpolation as the frame generator.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/post/frame_generator.hpp>

namespace rendering_engine
{
    /**
     * @brief AMD FidelityFX SDK 1.1.4's frame interpolation, FSR 3's frame
     *        generation, as the frame generator (see @ref frame_generator
     *        for where it runs and what it reads and produces).
     *
     * Its own kernels (shaders/passes/fsr3_fi_*.hlsl over the vendored
     * FidelityFX headers, include/fsr3_frame_interpolation.hlsli) run as
     * compute dispatches in FidelityFX's order, given what FidelityFX's
     * runtime would give them (fsr3_frame_interpolation_constants.hpp). Each
     * frame, at the render resolution, the preparation dilates the frame's
     * motion vectors and depth and reconstructs the previous frame's depth,
     * and the setup empties the motion vector fields and counts the frames
     * since the last reset. On a frame it generates: the depth of the frame
     * between, the game motion vector field (each pixel's motion halved,
     * scattered to where it lies between, the nearest winning), its
     * inpainting pyramid, the disocclusion mask, then at the display
     * resolution the interpolation of the previous and the current composed
     * image along the field, the inpainting pyramid of what it found and the
     * inpainting of what neither image shows. Every frame it then keeps the
     * composed image for the next one.
     *
     * It interpolates the composition before the UI, so the UI the renderer
     * draws over the generated image is the frame's own, and is handed no
     * distortion field and no optical flow: the interpolation follows the
     * game's motion vectors, as FidelityFX's would with an optical flow that
     * finds no motion. A frame with no frame before it (a reset,
     * @ref frame_generator_frame::reset) keeps its image and generates none.
     *
     * The resources follow the render and display sizes, created the first
     * frame and again when either changes, which resets.
     *
     * It needs compute and storage images in several formats
     * (@ref fsr3_frame_generation_device_problem); the renderer makes it the
     * generator only on a device that has them.
     */
    struct fsr3_frame_generator final : frame_generator
    {
        /**
         * @brief Creates the kernels' pipelines on @p device.
         * @throws std::runtime_error when a kernel does not compile or a pipeline cannot be created.
         */
        explicit fsr3_frame_generator(gpu::device& device);
        ~fsr3_frame_generator() override;

        fsr3_frame_generator(const fsr3_frame_generator&) = delete;
        fsr3_frame_generator& operator=(const fsr3_frame_generator&) = delete;

        std::string device_problem(const gpu::device& device) const override;

    private:
        bool prepare_generation(const frame_generator_frame& frame) override;
        void
        record_generation(gpu::command_encoder& encoder, const frame_generator_frame& frame, bool generates) override;

        /** @brief One kernel: its module, its bind-group layout and its pipeline. */
        struct kernel
        {
            gpu::shader_module shader{};
            gpu::bind_group_layout layout{};
            gpu::pipeline pipeline{};
        };

        // (Re)creates every resource at the render and display sizes, as
        // FidelityFX sizes them; false when the device could not create one.
        bool create_resources(uint32_t render_width, uint32_t render_height, uint32_t width, uint32_t height);
        void destroy_resources();
        void destroy_bind_groups();
        bool rebuild_bind_groups(gpu::texture color, gpu::texture depth, gpu::texture velocity, gpu::texture output);
        void release();

        void dispatch(gpu::command_encoder& encoder,
                      const kernel& k,
                      gpu::bind_group group,
                      std::span<const uint32_t> offsets,
                      uint32_t groups_x,
                      uint32_t groups_y) const;

        kernel m_clear_depth{};
        kernel m_reconstruct_and_dilate{};
        kernel m_setup{};
        kernel m_reconstruct_previous_depth{};
        kernel m_game_motion_vector_field{};
        kernel m_game_vector_field_pyramid{};
        kernel m_disocclusion_mask{};
        kernel m_interpolate{};
        kernel m_inpainting_pyramid{};
        kernel m_inpainting{};
        kernel m_keep_source{};

        // The sizes the resources were made at; 0 while there are none.
        uint32_t m_render_width{0};
        uint32_t m_render_height{0};
        uint32_t m_width{0};
        uint32_t m_height{0};
        uint32_t m_pyramid_mips{0};

        // At the render resolution.
        gpu::texture m_dilated_motion_vectors{};
        gpu::texture m_dilated_depth{};
        gpu::texture m_reconstructed_previous_depth{};
        gpu::texture m_reconstructed_interpolated_depth{};
        gpu::texture m_game_field_x{};
        gpu::texture m_game_field_y{};
        gpu::texture m_disocclusion_mask_texture{};
        // At the display resolution: the image kept from the frame before,
        // and the inpainting pyramid, from half of it.
        gpu::texture m_previous_source{};
        gpu::texture m_inpainting_pyramid_texture{};
        // The two counters: the pyramids' work groups done and the frames
        // since the last reset.
        gpu::buffer m_counters{};
        // Whether m_previous_source holds an image of the frame before.
        bool m_has_previous{false};

        gpu::bind_group m_clear_previous_group{};
        gpu::bind_group m_clear_interpolated_group{};
        gpu::bind_group m_reconstruct_and_dilate_group{};
        gpu::bind_group m_setup_group{};
        gpu::bind_group m_reconstruct_previous_depth_group{};
        gpu::bind_group m_game_motion_vector_field_group{};
        gpu::bind_group m_game_vector_field_pyramid_group{};
        gpu::bind_group m_disocclusion_mask_group{};
        gpu::bind_group m_interpolate_group{};
        gpu::bind_group m_inpainting_pyramid_group{};
        gpu::bind_group m_inpainting_group{};
        gpu::bind_group m_keep_source_group{};
        gpu::texture m_bound_color{};
        gpu::texture m_bound_depth{};
        gpu::texture m_bound_velocity{};
        gpu::texture m_bound_output{};

        // What prepare_generation() worked out for record_generation(): the
        // constant blocks in the device's upload buffer and the pyramids'
        // work groups.
        uint32_t m_constants_offset{0};
        uint32_t m_game_pyramid_offset{0};
        uint32_t m_pyramid_offset{0};
        std::array<uint32_t, 2> m_game_pyramid_groups{};
        std::array<uint32_t, 2> m_pyramid_groups{};
    };
} // namespace rendering_engine
