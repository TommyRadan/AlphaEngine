// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file upscaler_selection.hpp
 * @brief Which temporal upscaler the renderer runs, at which render scale and with which texture mip bias, from
 *        the graphics settings and from what the build and the device offer.
 *
 * Device-free so the decision is unit-testable: the renderer asks the device what FSR 2 needs of it
 * (@ref fsr2_device_problem) and calls @ref select_upscaler once at init, logging the selection's
 * @ref upscaler_selection::fallback_reason, when it has one, as one warning.
 */

#pragma once

#include <functional>
#include <span>
#include <string>

#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/graphics_settings.hpp>

namespace rendering_engine
{
    /**
     * @brief The render scale @p quality names: 1 (native), 0.67 (quality), 0.59 (balanced), 0.5 (performance) or
     *        0.33 (ultra performance), the inverses of FSR 2's upscale ratios 1.5, 1.7, 2 and 3 to two places.
     */
    float upscaler_quality_render_scale(upscaler_quality_mode quality) noexcept;

    /**
     * @brief The render scale the renderer runs at: @c graphics_settings::render_scale when it is set (above 0),
     *        raised to @c graphics_settings::min_render_scale and capped at @c graphics_settings::max_render_scale,
     *        and otherwise the scale @c graphics_settings::upscaler_quality names.
     */
    float effective_render_scale(const graphics_settings& settings) noexcept;

    /**
     * @brief The level-of-detail bias the surface textures are sampled with when @p upscaler resolves a scene
     *        rendered at @p render_scale.
     *
     * FSR 2 asks for @c log2(render_scale) - 1 (its @c log2(render/display) - 1): one level sharper than the
     * display resolution's footprint, -1 at native and -2 at half resolution, since its accumulation recovers
     * the detail the jittered frames sample. The engine's temporal AA samples at the unbiased level at every
     * scale, so the bias is 0 for @ref upscaler_kind::taa. A @p render_scale of 0 or less is taken as 1.
     *
     * The renderer sets the bias of the upscaler that runs once, at init (@c gpu::device::set_texture_lod_bias),
     * and the surface textures' samplers keep it: with FSR 2 running, temporal AA off (from the start or
     * switched off at runtime) keeps FSR 2's bias, so the textures sample sharper than the unresolved scene's
     * footprint.
     */
    float upscaler_mip_bias(upscaler_kind upscaler, float render_scale) noexcept;

    /** @brief One texture format FSR 2's passes keep their data in, and the uses they make of it. */
    struct upscaler_format_need
    {
        /** @brief The format. */
        gpu::texture_format format{gpu::texture_format::rgba8_unorm};

        /**
         * @brief The @c gpu::texture_usage bits @c device::format_support has to report for it:
         *        @c texture_usage_storage for every format, @c texture_usage_storage_read for one a pass reads
         *        back from a storage binding, @c texture_usage_storage_atomic for one it updates with atomics.
         */
        gpu::texture_usage usage{gpu::texture_usage_storage};

        /** @brief The format's name, for the message that says what a device lacks. */
        const char* name{""};
    };

    /**
     * @brief The texture formats FSR 2's passes write as storage images, with the uses beyond writing they need:
     *        @c rgba16_float (the prepared colour and the upscaled history), @c r32_uint (the reconstructed
     *        previous depth, which the depth pass updates with atomics), @c rg16_float (the dilated motion
     *        vectors and the lock status), @c r32_float (the dilated depth), @c r16_float (the luminance mip
     *        chain and the lock luma, read back by the downsampler), @c r8_unorm (the new locks, read back by the
     *        accumulation), @c rgba8_unorm (the luma history), @c rg8_unorm (the dilated reactive masks) and
     *        @c rg32_float (the exposure, read back by the downsampler).
     */
    std::span<const upscaler_format_need> fsr2_format_needs() noexcept;

    /** @brief The uses a device supports for a texture format, as @c gpu::device::format_support reports them. */
    using format_support_query = std::function<gpu::texture_usage(gpu::texture_format)>;

    /**
     * @brief Why a device cannot run FSR 2, or an empty string when it can.
     *
     * @param compute Whether the device runs compute shaders (@c gpu::device_features::compute).
     * @param format_support The device's @c format_support, asked for each of @ref fsr2_format_needs.
     * @return One sentence naming the first thing missing: compute shaders, or each format whose uses the
     *         device lacks with the uses (`r32_uint (storage atomics)`).
     */
    std::string fsr2_device_problem(bool compute, const format_support_query& format_support);

    /**
     * @brief What a device's formats lack of what FSR 2 needs, or an empty string when they hold it.
     *
     * @param format_support The device's @c format_support, asked for each of @ref fsr2_format_needs.
     * @return The lack alone, without the device as its subject (`texture uses FSR 2 needs: r32_uint (storage
     *         atomics)`), the way a feature plan's entry names what is missing; @ref fsr2_device_problem puts
     *         "the device lacks" in front of it.
     */
    std::string fsr2_format_lack(const format_support_query& format_support);

    /**
     * @brief Each of @p needs whose uses @p format_support lacks, with the first use it lacks, comma-separated
     *        (`r32_uint (storage atomics), rg8_unorm (storage)`); empty when the device has them all.
     */
    std::string missing_format_uses(std::span<const upscaler_format_need> needs,
                                    const format_support_query& format_support);

    /** @brief What the build and the device offer the temporal upscalers, for @ref select_upscaler. */
    struct upscaler_availability
    {
        /** @brief Whether the build has FSR 2's passes. */
        bool fsr2_built{false};

        /** @brief Why the device cannot run FSR 2 (@ref fsr2_device_problem); empty when it can. */
        std::string fsr2_device_problem;
    };

    /** @brief The temporal upscaler the renderer runs and how (@ref select_upscaler). */
    struct upscaler_selection
    {
        /** @brief The upscaler that runs: the one the settings ask for, or temporal AA in its place. */
        upscaler_kind upscaler{upscaler_kind::taa};

        /** @brief The scene's render resolution as a fraction of the output (@ref effective_render_scale). */
        float render_scale{1.0f};

        /** @brief The surface textures' level-of-detail bias (@ref upscaler_mip_bias of the upscaler that runs). */
        float texture_mip_bias{0.0f};

        /** @brief Why the upscaler the settings ask for does not run, or empty when it does. */
        std::string fallback_reason;
    };

    /**
     * @brief The temporal upscaler the renderer runs for @p settings on what @p availability offers.
     *
     * The upscaler @c graphics_settings::upscaler names runs when the build has it and the device can run it;
     * otherwise temporal AA runs in its place and @ref upscaler_selection::fallback_reason says why. The render
     * scale is @ref effective_render_scale's either way, since temporal AA upscales as well.
     */
    upscaler_selection select_upscaler(const graphics_settings& settings, const upscaler_availability& availability);
} // namespace rendering_engine
