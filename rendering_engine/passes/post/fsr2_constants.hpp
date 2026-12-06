// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fsr2_constants.hpp
 * @brief What the FSR 2 kernels are given each frame, worked out on the CPU: the projection jitter, the
 *        constant blocks and the luminance pyramid's dispatch.
 *
 * Device-free so it is unit-testable against FidelityFX Super Resolution 2.2's reference (ffx_fsr2.cpp, which
 * the engine does not link). The constant blocks are laid out as shaders/include/fsr2.hlsli and
 * shaders/passes/fsr2_luminance_pyramid.hlsl declare them.
 *
 * FSR 2 measures the jitter in render pixels with y down the image, where the engine's
 * @ref frame_context::jitter is in NDC with y up; @ref fsr2_jitter_ndc and @ref fsr2_jitter_pixels convert
 * between the two. Its motion vectors are UV offsets from the current position to the previous one, the negative
 * of the velocity pass's, so @ref fsr2_frame_constants scales them by -1.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <core/math/math.hpp>

namespace rendering_engine
{
    /**
     * @brief The level of FSR 2's luminance mip chain the accumulation reads to detect shading changes, as
     *        FSR 2 fixes it (FFX_FSR2_SHADING_CHANGE_MIP_LEVEL): level 4 of a chain whose base is half the
     *        render resolution, a 32nd of it.
     */
    constexpr int32_t fsr2_luma_mip_level = 4;

    /**
     * @brief The levels of the luminance mip chain FSR 2's kernels touch: the downsampler writes level
     *        @ref fsr2_luma_mip_level and level 5, from which it reduces the rest within the dispatch.
     */
    constexpr uint32_t fsr2_luminance_mip_count = 6;

    /**
     * @brief Whether FSR 2 runs on a scene rendered @p render_width x @p render_height: at least 32 texels each
     *        way and 64 the longer way, so the luminance chain (@ref fsr2_luminance_mip_count levels over half
     *        the render resolution) has a texel at every level the kernels read.
     */
    bool fsr2_render_size_supported(uint32_t render_width, uint32_t render_height) noexcept;

    /**
     * @brief FSR 2's sub-pixel jitter for frame @p index of a sequence @p phase_count frames long, in render
     *        pixels with y down the image, each component in [-0.5, 0.5): the Halton (2, 3) point
     *        @c (index % phase_count) + 1, centred, as ffxFsr2GetJitterOffset gives it. A @p phase_count of 0
     *        is taken as 1.
     */
    core::math::vec2 fsr2_jitter_offset(uint64_t index, uint32_t phase_count) noexcept;

    /**
     * @brief The projection jitter, in NDC units of the render target (@ref frame_context::jitter), FSR 2
     *        renders frame @p frame_index with when a scene @p render_width x @p render_height is upscaled to
     *        @p output_width across: @ref fsr2_jitter_offset over @ref upscaler_jitter_phase_count frames, a
     *        pixel being 2 / width of NDC and NDC y running up. Zero for a zero render size.
     */
    core::math::vec2 fsr2_jitter_ndc(uint64_t frame_index,
                                     uint32_t render_width,
                                     uint32_t render_height,
                                     uint32_t output_width) noexcept;

    /**
     * @brief The jitter FSR 2's kernels read (its @c Jitter()) for the NDC jitter @p jitter_ndc of a target
     *        @p render_width x @p render_height: in render pixels, with y down the image.
     */
    core::math::vec2
    fsr2_jitter_pixels(const core::math::vec2& jitter_ndc, uint32_t render_width, uint32_t render_height) noexcept;

    /**
     * @brief The factors FSR 2 turns a device depth into a view-space distance and a position with (its
     *        @c fDeviceToViewDepth), and the tangent of the horizontal half field of view, for @p projection.
     */
    struct fsr2_view_factors
    {
        /**
         * @brief Distance @c Z = [1] / (depth - [0]); a view-space position is
         *        @c ([2] * ndc.x * Z, [3] * ndc.y * Z, Z).
         */
        std::array<float, 4> device_to_view_depth{};
        /** @brief The tangent of half the horizontal field of view; 0 for an orthographic projection. */
        float tan_half_fov{0.0f};
    };

    /**
     * @brief @ref fsr2_view_factors for the engine's @p projection (right-handed, depth 0 at the near plane and
     *        1 at the far one, as @c core::math::perspective builds it).
     *
     * For a perspective projection, finite or infinite, the factors are exact: they are read from the matrix,
     * where FSR 2's reference derives the same values from the near and far planes and the field of view. An
     * orthographic projection maps depth linearly, which FSR 2's hyperbolic form cannot; it is given FSR 2's
     * factors for planes at half its far plane and its far plane, which order depths as the projection does, so
     * FSR 2's tests that compare relative distances (its disocclusion and depth divergence) are approximate for
     * it, and no field of view.
     */
    fsr2_view_factors fsr2_projection_factors(const core::math::mat4& projection) noexcept;

    /**
     * @brief The constants every FSR 2 kernel reads, as shaders/include/fsr2.hlsli declares them (std140): FSR 2's
     *        own block (its @c FfxFsr2Constants) and one field of the engine's.
     */
    struct fsr2_constants
    {
        std::array<int32_t, 2> render_size{};
        std::array<int32_t, 2> max_render_size{};
        std::array<int32_t, 2> display_size{};
        std::array<int32_t, 2> input_color_resource_dimensions{};
        std::array<int32_t, 2> luma_mip_dimensions{};
        int32_t luma_mip_level_to_use{fsr2_luma_mip_level};
        /** @brief 0 on a frame that drops the history, counting up from there. */
        int32_t frame_index{0};

        std::array<float, 4> device_to_view_depth{};
        /** @brief The jitter in render pixels, y down (@ref fsr2_jitter_pixels). */
        std::array<float, 2> jitter{};
        /** @brief What the velocity texture's values are scaled by into FSR 2's motion vectors. */
        std::array<float, 2> motion_vector_scale{};
        /** @brief The render size over the display size. */
        std::array<float, 2> downscale_factor{};
        std::array<float, 2> motion_vector_jitter_cancellation{};
        float pre_exposure{1.0f};
        float previous_frame_pre_exposure{1.0f};
        float tan_half_fov{0.0f};
        /** @brief The jitter phase count the locks fade over, which follows the sequence's length a frame at a time. */
        float jitter_sequence_length{0.0f};
        /** @brief The frame's duration in seconds, clamped to [0, 1]. */
        float delta_time{0.0f};
        float dynamic_res_change_factor{0.0f};
        float view_space_to_meters_factor{1.0f};

        /**
         * @brief 1 when the input exposure is the engine's eye adaptation (its g is log2 of the exposure), 0 when
         *        it is FSR 2's own auto exposure (its r is the exposure).
         */
        uint32_t engine_exposure{0};
    };
    static_assert(sizeof(fsr2_constants) == 128, "fsr2_constants must match the std140 block in fsr2.hlsli");
    static_assert(offsetof(fsr2_constants, device_to_view_depth) == 48);
    static_assert(offsetof(fsr2_constants, jitter) == 64);
    static_assert(offsetof(fsr2_constants, pre_exposure) == 96);
    static_assert(offsetof(fsr2_constants, view_space_to_meters_factor) == 120);
    static_assert(offsetof(fsr2_constants, engine_exposure) == 124);

    /** @brief What FSR 2 carries from one frame of a view to the next. */
    struct fsr2_history
    {
        /** @brief The last frame's @ref fsr2_constants::frame_index. */
        int32_t frame_index{0};
        /** @brief The last frame's @ref fsr2_constants::jitter_sequence_length; 0 before the first frame. */
        float jitter_phase_count{0.0f};
    };

    /** @brief One frame's inputs to @ref fsr2_frame_constants. */
    struct fsr2_frame_inputs
    {
        uint32_t render_width{0};
        uint32_t render_height{0};
        uint32_t output_width{0};
        uint32_t output_height{0};
        /** @brief The frame's projection jitter in NDC (@ref frame_context::jitter). */
        core::math::vec2 jitter_ndc{0.0f, 0.0f};
        /** @brief The camera's unjittered projection. */
        core::math::mat4 projection{};
        float delta_seconds{0.0f};
        /** @brief Whether the frame drops the history (@c upscaler_frame::reset). */
        bool reset{true};
        /** @brief Whether the input exposure is the engine's eye adaptation (@ref fsr2_constants::engine_exposure). */
        bool engine_exposure{false};
    };

    /**
     * @brief The frame's @ref fsr2_constants, as ffxFsr2ContextDispatch fills them for a scene rendered at
     *        @p inputs' render size into textures of that size, and @p history carried on to the next frame.
     *
     * A reset starts the frame index at 0 and sets the jitter phase count to the sequence's length
     * (@ref upscaler_jitter_phase_count); otherwise the index counts up and the phase count steps one toward
     * that length, so the locks fade over a sequence that changes length gradually. The motion vectors are
     * the velocity pass's UV offsets negated, there is no pre-exposure (1) and FSR 2's view space is in metres
     * (a factor of 1).
     */
    fsr2_constants fsr2_frame_constants(const fsr2_frame_inputs& inputs, fsr2_history& history) noexcept;

    /** @brief The luminance pyramid's constants, as shaders/passes/fsr2_luminance_pyramid.hlsl declares them. */
    struct fsr2_spd_constants
    {
        /** @brief The number of levels the downsampler reduces through. */
        uint32_t mips{0};
        uint32_t num_work_groups{0};
        std::array<uint32_t, 2> work_group_offset{};
        std::array<uint32_t, 2> render_size{};
    };
    static_assert(sizeof(fsr2_spd_constants) == 24,
                  "fsr2_spd_constants must match the std140 block in fsr2_luminance_pyramid.hlsl");
    static_assert(offsetof(fsr2_spd_constants, work_group_offset) == 8);
    static_assert(offsetof(fsr2_spd_constants, render_size) == 16);

    /** @brief The luminance pyramid's dispatch: its work groups and its constants. */
    struct fsr2_spd_dispatch
    {
        uint32_t groups_x{0};
        uint32_t groups_y{0};
        fsr2_spd_constants constants{};
    };

    /**
     * @brief The luminance pyramid's dispatch over a scene @p render_width x @p render_height, as FidelityFX's
     *        SpdSetup lays it out over the whole image: a work group per 64 x 64 texels, and as many levels as
     *        halve the longer side down to one texel, at most 12.
     */
    fsr2_spd_dispatch fsr2_spd_setup(uint32_t render_width, uint32_t render_height) noexcept;
} // namespace rendering_engine
