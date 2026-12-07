// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file post_process_settings.hpp
 * @brief Startup values of the post-processing chain and its `settings.json` / `ALPHAENGINE_*` / command-line
 *        surface.
 */

#pragma once

#include <string>

#include <core/export.hpp>

namespace rendering_engine
{
    /** @brief Tonemap curve selected by @ref post_process_settings::tonemap. */
    enum class tonemap_curve
    {
        none,     /**< No curve: the exposed colour is only clamped and gamma encoded. */
        reinhard, /**< Reinhard's x / (1 + x) shoulder. */
        aces,     /**< Krzysztof Narkowicz's ACES filmic approximation. */
    };

    /** @brief The lowercase name of @p curve (`none`, `reinhard`, `aces`). */
    ALPHA_API const char* tonemap_curve_name(tonemap_curve curve) noexcept;

    /** @brief Sampling quality selected by @ref post_process_settings::ambient_occlusion_quality. */
    enum class ambient_occlusion_level
    {
        low,    /**< One direction of four steps each way per pixel. */
        medium, /**< Two directions of six steps each way. */
        high,   /**< Four directions of eight steps each way. */
    };

    /** @brief The lowercase name of @p level (`low`, `medium`, `high`). */
    ALPHA_API const char* ambient_occlusion_level_name(ambient_occlusion_level level) noexcept;

    /** @brief Gather quality selected by @ref post_process_settings::depth_of_field_quality. */
    enum class depth_of_field_level
    {
        low,    /**< Two rings of taps per half-resolution pixel: 25 taps. */
        medium, /**< Three rings: 49 taps. */
        high,   /**< Four rings: 81 taps. */
    };

    /** @brief The lowercase name of @p level (`low`, `medium`, `high`). */
    ALPHA_API const char* depth_of_field_level_name(depth_of_field_level level) noexcept;

    /** @brief Quality selected by @ref post_process_settings::subsurface_scattering_quality. */
    enum class subsurface_scattering_level
    {
        low,    /**< No screen-space pass: the materials pre-integrate their scattering over the curvature. */
        medium, /**< The screen-space diffusion with 11 taps a direction. */
        high,   /**< The screen-space diffusion with 21 taps a direction. */
    };

    /** @brief The lowercase name of @p level (`low`, `medium`, `high`). */
    ALPHA_API const char* subsurface_scattering_level_name(subsurface_scattering_level level) noexcept;

    /**
     * @brief Startup values of the post-processing chain, read once during rendering-engine init.
     *
     * Seeds @c rendering_engine::post_settings, which the renderer (and the debug overlay's Post panel) then tunes
     * live through @c rendering_engine::renderer::set_post_settings; nothing is written back here. The defaults match
     * @c rendering_engine::post_settings' own, so an absent `post` section renders exactly as before. Whether temporal
     * AA starts enabled stays @ref graphics_settings::temporal_aa (the renderer switches it at runtime); only its
     * feedback weight lives here.
     */
    struct post_process_settings
    {
        /** @brief Manual pre-curve exposure scale; ignored while @ref auto_exposure is on. */
        float exposure{1.0f};

        /** @brief Tonemap curve applied after the exposure. */
        tonemap_curve tonemap{tonemap_curve::aces};

        /** @brief Whether the HDR bloom glow runs. */
        bool bloom{true};

        /** @brief HDR luminance above which pixels start to bloom. */
        float bloom_threshold{1.0f};

        /** @brief Soft-knee width of the bloom bright pass, as a fraction of @ref bloom_threshold. */
        float bloom_knee{0.5f};

        /** @brief Overall bloom glow strength blended back into the scene colour. */
        float bloom_strength{0.6f};

        /** @brief Steady-state weight of the temporal-AA history in its resolve blend. */
        float taa_feedback{0.9f};

        /** @brief Whether FXAA smooths the final image (off degrades the pass to a straight copy). */
        bool fxaa{true};

        /** @brief Whether ground-truth ambient occlusion darkens the ambient and image-based light. */
        bool ambient_occlusion{false};

        /** @brief World-space radius around a pixel that occludes it. */
        float ambient_occlusion_radius{1.0f};

        /** @brief Exponent on the ambient occlusion's visibility (1 is physical, 0 removes it). */
        float ambient_occlusion_intensity{1.0f};

        /** @brief Directions and steps the ambient occlusion searches per pixel. */
        ambient_occlusion_level ambient_occlusion_quality{ambient_occlusion_level::medium};

        /** @brief Whether the lit materials trace screen-space reflections through the previous frame. */
        bool screen_space_reflections{false};

        /** @brief World-space length of a traced screen-space reflection. */
        float screen_space_reflection_max_distance{30.0f};

        /** @brief World-space thickness a screen-space reflection takes every surface to have. */
        float screen_space_reflection_thickness{0.1f};

        /** @brief Perceptual roughness from which surfaces keep the probes' reflection alone. */
        float screen_space_reflection_max_roughness{0.5f};

        /** @brief Most steps of a screen-space reflection's trace. */
        unsigned int screen_space_reflection_steps{64};

        /** @brief Whether the volumetric fog pass raymarches the scene's height fog. */
        bool volumetric_fog{false};

        /** @brief Multiplier on the height-fog density the volumetric pass marches. */
        float volumetric_fog_density_scale{1.0f};

        /** @brief Henyey-Greenstein anisotropy of the volumetric fog's phase function, in (-1, 1). */
        float volumetric_fog_anisotropy{0.2f};

        /** @brief World-space distance from the camera the volumetric march stops at. */
        float volumetric_fog_max_distance{64.0f};

        /** @brief Volumetric march steps per ray. */
        unsigned int volumetric_fog_steps{32};

        /** @brief Scale on the volumetric fog's in-scattered light. */
        float volumetric_fog_intensity{1.0f};

        /**
         * @brief Colour-grading lookup table: an image path (resolved through the virtual filesystem like any
         *        other asset) of an N^2 x N strip LUT, applied to the display-referred colour after the tonemap
         *        curve and gamma encode. Empty (the default) turns grading off.
         */
        std::string grading_lut;

        /** @brief Blend between the ungraded (0) and the fully graded (1) colour. */
        float grading_intensity{1.0f};

        /**
         * @brief Whether a camera whose lens asks for depth of field (@c camera::set_lens) gets it; off turns it
         *        off for every camera.
         */
        bool depth_of_field{true};

        /** @brief Rings of taps the depth of field gathers each half-resolution pixel's blur from. */
        depth_of_field_level depth_of_field_quality{depth_of_field_level::medium};

        /** @brief The largest depth-of-field blur radius, as a fraction of the image height. */
        float depth_of_field_max_radius{0.02f};

        /**
         * @brief Whether the screen-space diffusion blurs the lighting of the surfaces with a scattering profile;
         *        off, they pre-integrate it over their curvature.
         */
        bool subsurface_scattering{true};

        /** @brief The screen-space diffusion's taps, or `low` for the pre-integrated term alone. */
        subsurface_scattering_level subsurface_scattering_quality{subsurface_scattering_level::medium};

        /** @brief Whether motion blur smears the HDR scene colour along the per-pixel motion vectors. */
        bool motion_blur{false};

        /** @brief Shutter scale: the fraction of a frame's motion the blur spans (0.5 is a 180-degree shutter). */
        float motion_blur_intensity{0.5f};

        /** @brief Taps along each pixel's motion vector. */
        unsigned int motion_blur_samples{8};

        /** @brief Longest blur, in pixels, a single pixel's motion may produce. */
        float motion_blur_max_radius{32.0f};

        /** @brief Whether eye adaptation drives the tonemap exposure instead of @ref exposure. */
        bool auto_exposure{false};

        /** @brief Lower bound of the metered scene brightness, in EV100 (brightens dark scenes up to here only). */
        float auto_exposure_min_ev{-4.0f};

        /** @brief Upper bound of the metered scene brightness, in EV100 (darkens bright scenes down to here only). */
        float auto_exposure_max_ev{16.0f};

        /** @brief Adaptation rate, per second, while the scene gets brighter. */
        float auto_exposure_speed_up{3.0f};

        /** @brief Adaptation rate, per second, while the scene gets darker. */
        float auto_exposure_speed_down{1.0f};

        /** @brief Stops added on top of the adapted exposure (positive brightens). */
        float auto_exposure_compensation{0.0f};

        // The lens and film effects' switches sit together, ahead of their shapes, so the struct packs them.

        /**
         * @brief Whether a camera whose lens asks for a lens flare (@c camera::set_lens) gets one; off turns it off
         *        for every camera.
         */
        bool lens_flare{true};

        /**
         * @brief Whether a camera whose lens asks for chromatic aberration (@c camera::set_lens) gets it; off turns
         *        it off for every camera.
         */
        bool chromatic_aberration{true};

        /** @brief Whether a camera whose lens asks for a vignette gets it; off turns it off for every camera. */
        bool vignette{true};

        /** @brief Whether a camera whose lens asks for film grain gets it; off turns it off for every camera. */
        bool film_grain{true};

        /** @brief Whether a camera whose lens asks for sharpening gets it; off turns it off for every camera. */
        bool sharpen{true};

        /** @brief Brightness, past the bloom threshold, a blurred highlight needs to flare. */
        float lens_flare_threshold{0.0f};

        /** @brief Ghosts in the lens flare's row. */
        unsigned int lens_flare_ghosts{4};

        /** @brief The step between the lens flare's ghosts, a fraction of the way to the image's centre. */
        float lens_flare_ghost_spacing{0.35f};

        /** @brief The lens flare's halo radius, in image heights. */
        float lens_flare_halo_radius{0.45f};

        /** @brief The lens flare's halo brightness beside its ghosts'. */
        float lens_flare_halo_strength{0.5f};

        /** @brief How far apart the red and the blue of the lens flare lie, in image heights. */
        float lens_flare_dispersion{0.004f};

        /** @brief Samples the chromatic aberration takes along the line from the image's centre through each pixel. */
        unsigned int chromatic_aberration_samples{3};

        /** @brief How far in from the corners the vignette starts, the corners at 1. */
        float vignette_smoothness{0.6f};

        /** @brief From 0, a vignette the shape of the image, to 1, a round one. */
        float vignette_roundness{1.0f};

        /** @brief The size of a grain, in output pixels. */
        float film_grain_size{1.5f};

        /** @brief From 0, grain over every brightness alike, to 1, grain only in the mid-tones. */
        float film_grain_response{0.8f};

        /** @brief Distance, in pixels, of the neighbours the sharpening compares each pixel with. */
        float sharpen_radius{1.0f};
    };
} // namespace rendering_engine
