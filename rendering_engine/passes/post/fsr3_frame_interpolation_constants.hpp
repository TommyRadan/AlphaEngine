// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fsr3_frame_interpolation_constants.hpp
 * @brief What FidelityFX's runtime would hand the FSR 3 frame
 *        interpolation kernels each frame, worked out without a device.
 *
 * FidelityFX SDK 1.1.4's frame interpolation (ffx_frameinterpolation.cpp)
 * fills its constant block from what the application describes: the render
 * and display sizes, the camera's planes and field of view, the jitter and
 * the scale of the motion vectors. These functions fill the same block from
 * what the engine has, so the kernels (shaders/passes/fsr3_fi_*.hlsl) read
 * what FidelityFX's own runtime would give them, and work out the
 * inpainting pyramids' single-pass downsample as its @c ffxSpdSetup does.
 * Device-free and unit-tested against FidelityFX's formulas.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/upscaler_selection.hpp>

namespace rendering_engine
{
    /**
     * @brief The levels of the inpainting pyramid the kernels write, FidelityFX's 13 storage images, from half
     *        the display size down; a pyramid of fewer levels binds its last level in the place of the rest.
     */
    constexpr uint32_t fsr3_fi_pyramid_levels = 13;

    /** @brief The optical flow's block size FSR 3 hands its frame interpolation, in display pixels. */
    constexpr int32_t fsr3_fi_optical_flow_block_size = 8;

    /**
     * @brief The constant block every kernel reads (std140), as FidelityFX's
     *        @c FrameInterpolationConstants and the @c cbFI of
     *        shaders/include/fsr3_frame_interpolation.hlsli lay it out.
     */
    struct fsr3_fi_constants
    {
        std::array<int32_t, 2> render_size{};
        std::array<int32_t, 2> display_size{};

        std::array<float, 2> display_size_rcp{};
        float camera_near{0.0f};
        float camera_far{0.0f};

        std::array<int32_t, 2> upscaler_target_size{};
        int32_t mode{0};
        int32_t reset{0};

        /** @brief Distance @c Z = [1] / (depth - [0]); [2] and [3] the tangents of half the fields of view. */
        std::array<float, 4> device_to_view_depth{};

        float delta_time{0.0f};
        int32_t hudless_attached_factor{0};
        std::array<int32_t, 2> distortion_field_size{1, 1};

        std::array<float, 2> optical_flow_scale{};
        int32_t optical_flow_block_size{fsr3_fi_optical_flow_block_size};
        uint32_t dispatch_flags{0};

        std::array<int32_t, 2> max_render_size{};
        int32_t optical_flow_half_res_mode{0};
        int32_t num_instances{0};

        std::array<int32_t, 2> interpolation_rect_base{};
        std::array<int32_t, 2> interpolation_rect_size{};

        std::array<float, 3> debug_bar_color{};
        /** @brief 0: sRGB, the composition's encoding. */
        uint32_t back_buffer_transfer_function{0};

        std::array<float, 2> min_max_luminance{};
        float tan_half_fov{0.0f};
        int32_t pad{0};

        /** @brief The frame's jitter in render pixels, FidelityFX's jitter offset. */
        std::array<float, 2> jitter{};
        /** @brief What the motion vectors are multiplied by to read as FidelityFX's UV offset to the previous frame. */
        std::array<float, 2> motion_vector_scale{};
    };
    static_assert(sizeof(fsr3_fi_constants) == 176,
                  "fsr3_fi_constants must match the std140 block in fsr3_frame_interpolation.hlsli");
    static_assert(offsetof(fsr3_fi_constants, device_to_view_depth) == 48);
    static_assert(offsetof(fsr3_fi_constants, optical_flow_scale) == 80);
    static_assert(offsetof(fsr3_fi_constants, max_render_size) == 96);
    static_assert(offsetof(fsr3_fi_constants, interpolation_rect_base) == 112);
    static_assert(offsetof(fsr3_fi_constants, debug_bar_color) == 128);
    static_assert(offsetof(fsr3_fi_constants, back_buffer_transfer_function) == 140);
    static_assert(offsetof(fsr3_fi_constants, min_max_luminance) == 144);
    static_assert(offsetof(fsr3_fi_constants, jitter) == 160);
    static_assert(offsetof(fsr3_fi_constants, motion_vector_scale) == 168);

    /** @brief What the engine knows of a frame that the constant block is filled from. */
    struct fsr3_fi_frame_inputs
    {
        /** @brief The size the scene, its depth and motion vectors are rendered at. */
        uint32_t render_width{0};
        uint32_t render_height{0};
        /** @brief The size of the composed image interpolated, and of the image generated. */
        uint32_t display_width{0};
        uint32_t display_height{0};
        /** @brief The camera's unjittered projection. */
        core::math::mat4 projection{};
        /** @brief The frame's jitter in NDC units of the render target, y up (frame_context::jitter). */
        core::math::vec2 jitter_ndc{0.0f, 0.0f};
        float delta_seconds{0.0f};
        /** @brief Whether there is no frame before this one to interpolate from. */
        bool reset{true};
    };

    /**
     * @brief The constant block for a frame, as FidelityFX's
     *        @c ffxFrameInterpolationPrepare and @c ffxFrameInterpolationDispatch fill it for FSR 3: the whole
     *        display interpolated, no HUD-less image or distortion field, the optical flow's scale and block size
     *        FSR 3 passes, the depth factors and field of view of the camera's projection
     *        (@ref fsr2_projection_factors, FidelityFX's @c setupDeviceDepthToViewSpaceDepthParams for the
     *        engine's depth), its planes, the jitter in render pixels and the engine's motion vectors (current
     *        minus previous UV) turned into FidelityFX's offset to the previous position. Device-free.
     */
    fsr3_fi_constants fsr3_fi_frame_constants(const fsr3_fi_frame_inputs& inputs) noexcept;

    /** @brief The inpainting pyramids' constant block (std140), FidelityFX's @c cbInpaintingPyramid. */
    struct fsr3_fi_pyramid_constants
    {
        uint32_t mips{0};
        uint32_t num_work_groups{0};
        std::array<uint32_t, 2> work_group_offset{};
    };
    static_assert(sizeof(fsr3_fi_pyramid_constants) == 16,
                  "fsr3_fi_pyramid_constants must match the std140 block in fsr3_frame_interpolation.hlsli");

    /** @brief A single-pass downsample: its work groups and its constant block. */
    struct fsr3_fi_pyramid_dispatch
    {
        uint32_t groups_x{0};
        uint32_t groups_y{0};
        fsr3_fi_pyramid_constants constants{};
    };

    /**
     * @brief The single-pass downsample of a @p width x @p height image at the origin into the inpainting
     *        pyramid, as FidelityFX's @c ffxSpdSetup lays it out: a work group per 64 x 64 tile, and the levels
     *        below the image down to the one whose longer side is 1, at most 12. Device-free.
     */
    fsr3_fi_pyramid_dispatch fsr3_fi_pyramid_setup(uint32_t width, uint32_t height) noexcept;

    /**
     * @brief The levels of the inpainting pyramid for a @p display_width x @p display_height display, FidelityFX's
     *        full mip chain of an image of half the display's size. Device-free.
     */
    uint32_t fsr3_fi_pyramid_mip_count(uint32_t display_width, uint32_t display_height) noexcept;

    /**
     * @brief The texture formats the frame interpolation kernels write as storage images, with the uses beyond
     *        writing they need: @c rgba16_float (the generated image and the inpainting pyramid, both read back),
     *        @c r32_uint (the reconstructed depths and the game motion vector field, updated with atomics),
     *        @c rg16_float (the dilated motion vectors), @c r32_float (the dilated depth) and @c rg8_unorm (the
     *        disocclusion mask).
     */
    std::span<const upscaler_format_need> fsr3_fi_format_needs() noexcept;

    /**
     * @brief Why a device cannot run FSR 3's frame interpolation, or an empty string when it can: compute
     *        shaders, and each of @ref fsr3_fi_format_needs with its uses. Device-free.
     */
    std::string fsr3_frame_generation_device_problem(bool compute, const format_support_query& format_support);
} // namespace rendering_engine
