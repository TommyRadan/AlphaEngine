// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <string>

#include <rendering_engine/post_process_settings.hpp>

namespace rendering_engine
{
    /**
     * @brief Tonemap operator @ref post_settings::tonemap_op selects.
     *
     * The enumerator values are the contract with the fragment shader's
     * @c Tonemap UBO — they are uploaded verbatim and branched on at draw
     * time, so they must not be reordered.
     */
    enum class tonemap_operator : int
    {
        /// No curve: the exposed colour is only clamped and gamma encoded.
        none = 0,
        /// Reinhard's x / (1 + x) shoulder.
        reinhard = 1,
        /// Krzysztof Narkowicz's ACES filmic approximation. The default.
        aces = 2,
    };

    /**
     * @brief Runtime-tunable bloom parameters (@ref post_settings::bloom).
     *
     * The defaults match @ref bloom_pass's compiled-in values: a threshold
     * of 1.0 HDR luminance, a soft knee half the threshold wide, and an
     * overall glow strength of 0.6 spread across the blur pyramid's mips.
     * @ref bloom_pass::record rewrites its UBOs only when a field here
     * differs from what it last uploaded, and a resize (which rebuilds the
     * whole pyramid) rebakes from whatever was last applied rather than
     * these defaults.
     */
    struct bloom_settings
    {
        /// Runtime on/off switch. Disabling it does not remove the pass
        /// from the pass list — @ref bloom_pass::record simply skips its
        /// draws, leaving the HDR scene colour it would have brightened
        /// untouched.
        bool enabled{true};

        /// HDR luminance above which pixels start to bloom.
        float threshold{1.0f};

        /// Soft-knee width, as a fraction of @ref threshold: 0 is a hard
        /// cutoff at the threshold, larger values fade more pixels in
        /// gradually as they approach it.
        float knee{0.5f};

        /// Overall glow strength blended back into the scene colour,
        /// distributed across the blur pyramid's mips.
        float strength{0.6f};
    };

    /**
     * @brief Runtime-tunable temporal-AA parameters (@ref post_settings::taa).
     *
     * @ref enabled switches temporal AA at runtime:
     * @ref renderer::set_post_settings enables or disables @ref taa_pass,
     * and the scene pass's projection jitter and the velocity pass's work
     * follow from the next frame. It starts from
     * @c rendering_engine::graphics_settings::temporal_aa. A degenerate
     * drawable registers no TAA pass, so the renderer stores what really
     * runs.
     *
     * @ref feedback is genuinely live: the steady-state weight of the
     * reprojected history in the resolve's blend (0 disables temporal
     * accumulation — every frame resolves from the current image alone;
     * closer to 1 keeps a longer, smoother but slower-to-settle history).
     * @ref taa_pass::prepare rewrites its UBO only when this differs from
     * the value it last uploaded.
     */
    struct taa_settings
    {
        bool enabled{true};
        float feedback{0.9f};
    };

    /**
     * @brief Runtime-tunable FXAA parameters (@ref post_settings::fxaa).
     *
     * @ref fxaa_pass always stays in the pass list — it is the pass that
     * writes the swapchain — so @ref enabled does not remove it: disabling
     * it bakes a zero edge step instead of the real one, which collapses
     * every off-centre tap onto the centre texel so the pass degrades to a
     * straight copy of its input, exactly like the degenerate-backbuffer
     * case it already handles at construction.
     */
    struct fxaa_settings
    {
        bool enabled{true};
    };

    /**
     * @brief Runtime-tunable volumetric fog parameters
     *        (@ref post_settings::volumetric).
     *
     * @ref volumetric_fog_pass raymarches the scene's exponential height
     * fog (@ref fog_settings::height_density, @c height_falloff and
     * @c reference_height, set through @ref renderer::set_fog) as a
     * participating medium lit by the scene lights, so the medium itself
     * is not duplicated here: with a height density of 0 there is nothing
     * to march and the pass draws nothing even while enabled. These fields
     * only tune how it is marched and lit. @ref volumetric_fog_pass::record
     * reads them every frame; there is no baked state to invalidate.
     *
     * Off by default, so the pass stays in the pass list but records no
     * draws and the image is exactly what it was without it.
     */
    struct volumetric_fog_settings
    {
        bool enabled{false};

        /// Multiplier on the height-fog density: the medium's extinction
        /// (and, at a white albedo, its scattering) coefficient per world
        /// unit is density_scale * the height fog's density at that point.
        float density_scale{1.0f};

        /// Henyey-Greenstein anisotropy g of the phase function, in
        /// (-1, 1): 0 scatters evenly in every direction, positive values
        /// scatter forward (bright halos looking toward a light), negative
        /// values back toward the light. Clamped to +-0.99 by the pass.
        float anisotropy{0.2f};

        /// World-space distance from the camera the march stops at; the
        /// scene beyond it keeps only the lit materials' analytic fog.
        float max_distance{64.0f};

        /// March steps per ray, clamped to [1, 128] by the pass. The
        /// per-pixel step jitter turns a low count's banding into noise
        /// that temporal AA averages away.
        int steps{32};

        /// Scale on the in-scattered light (not on the extinction).
        float intensity{1.0f};

        /// The steps a ray takes at least through each sparse volume it
        /// crosses (volumes/volume.hpp), clamped to [1, 128] by the pass;
        /// no step is shorter than the volume's smallest voxel.
        int volume_steps{48};
    };

    /**
     * @brief Whether @p settings make @ref volumetric_fog_pass march at
     *        all: enabled, with a positive density scale and reach.
     *
     * The lit materials' analytic height fog starts at @c max_distance
     * instead of the camera exactly when this holds, so the stretch the
     * pass marches is not attenuated twice.
     */
    inline bool volumetric_fog_active(const volumetric_fog_settings& settings)
    {
        return settings.enabled && settings.density_scale > 0.0f && settings.max_distance > 0.0f;
    }

    /**
     * @brief How many directions and steps @ref ambient_occlusion_pass
     *        searches per pixel for its horizons (see
     *        @ref ambient_occlusion_sampling_for).
     *
     * The startup settings name it as @c ambient_occlusion_level (low,
     * medium, high), which the renderer maps onto these.
     */
    enum class ambient_occlusion_quality : int
    {
        /// One slice of four steps each way.
        low = 0,
        /// Two slices of six steps each way. The default.
        medium = 1,
        /// Four slices of eight steps each way.
        high = 2,
    };

    /**
     * @brief Runtime-tunable ground-truth ambient occlusion
     *        (@ref post_settings::ambient_occlusion).
     *
     * @ref ambient_occlusion_pass computes it at half resolution from the
     * scene depth the depth pre-pass lays down, before the scene is shaded,
     * and the lit materials darken their ambient and image-based light by
     * it, never their direct light. While it is active the depth pre-pass
     * runs whatever @c graphics_settings::depth_prepass says, since the
     * scene pass shades with the occlusion of its own frame.
     *
     * A camera overrides these for its own view
     * (@c camera::set_ambient_occlusion). Off by default, so the pass stays
     * in the list but dispatches nothing and the image is exactly what it
     * was without it.
     */
    struct ambient_occlusion_settings
    {
        bool enabled{false};

        /// World-space distance around a pixel that occludes it: what lies
        /// further from it along the search fades out of its horizon.
        float radius{1.0f};

        /// Exponent on the visibility the pass computes: 1 is the physical
        /// result, above 1 darkens the occluded parts further, below 1
        /// lightens them and 0 removes the occlusion.
        float intensity{1.0f};

        /// The directions and steps per pixel.
        ambient_occlusion_quality quality{ambient_occlusion_quality::medium};

        constexpr bool operator==(const ambient_occlusion_settings& other) const noexcept = default;
    };

    /**
     * @brief Whether @p settings make @ref ambient_occlusion_pass run at
     *        all: enabled, with a positive radius and intensity.
     */
    inline bool ambient_occlusion_active(const ambient_occlusion_settings& settings)
    {
        return settings.enabled && settings.radius > 0.0f && settings.intensity > 0.0f;
    }

    /**
     * @brief Runtime-tunable screen-space reflections
     *        (@ref post_settings::screen_space_reflections).
     *
     * A lit material traces each fragment's reflection through the view's
     * previous frame, against the depth that frame left, and takes the
     * colour it finds there in place of the reflection probes' and the
     * environment's specular, blending back to them where the trace misses,
     * leaves the screen or the surface is too rough
     * (@ref screen_space_reflection_pass). Off by default, so the passes
     * stay in the list but dispatch nothing and the image is exactly what
     * it was without them.
     */
    struct screen_space_reflection_settings
    {
        bool enabled{false};

        /// The world-space length of the traced reflection.
        float max_distance{30.0f};

        /// How far behind the depth it meets a ray may pass and still hit
        /// it, in world units: the thickness every surface is taken to have.
        float thickness{0.1f};

        /// The perceptual roughness from which a surface keeps the probes'
        /// reflection alone; screen-space reflections fade out below it.
        float max_roughness{0.5f};

        /// The most steps of the trace through the depth pyramid.
        int max_steps{64};

        constexpr bool operator==(const screen_space_reflection_settings& other) const noexcept = default;
    };

    /**
     * @brief Whether @p settings make the screen-space reflections run at
     *        all: enabled, with a positive distance, roughness and step count.
     */
    inline bool screen_space_reflection_active(const screen_space_reflection_settings& settings)
    {
        return settings.enabled && settings.max_distance > 0.0f && settings.max_roughness > 0.0f &&
               settings.max_steps > 0;
    }

    /**
     * @brief Runtime-tunable colour grading (@ref post_settings::grading).
     *
     * @ref tonemap_pass applies a lookup table to the display-referred
     * colour it writes, after the tonemap curve and the gamma encode, and
     * blends the result with the ungraded colour by @ref intensity. The
     * table is an ordinary 2D image in the common "strip" layout (the
     * Unreal convention): N slices of N x N texels side by side, N^2 wide
     * and N high, black at the top-left; red rises left to right within a
     * slice, green rises top to bottom and blue rises slice by slice. The
     * identity table therefore maps every colour to itself, and a grade
     * authored in any image editor on top of it (or exported by a grading
     * tool at 16 or 32 texels per axis) reproduces that grade here.
     *
     * @ref renderer loads @ref lut through the asset cache as a
     * @c assets::color_space::linear texture (the stored values are already
     * the encoded output colours and must reach the shader unchanged) the
     * first frame after the path changes. An empty path, a table that
     * failed to load or is not N^2 x N, or an @ref intensity of 0 selects
     * the tonemap variant without the lookup, so grading costs nothing
     * while it is off.
     */
    struct color_grading_settings
    {
        /// Path of the strip LUT image, resolved through the virtual
        /// filesystem like any other asset. Empty turns grading off.
        std::string lut;

        /// Blend between the ungraded (0) and the fully graded (1) colour.
        float intensity{1.0f};
    };

    /**
     * @brief Runtime-tunable motion blur (@ref post_settings::motion_blur).
     *
     * @ref motion_blur_pass smears the HDR scene colour along each pixel's
     * motion vector from @ref velocity_pass, so it follows camera motion
     * over the static world (the velocity buffer does not model object
     * motion yet). Off by default: the pass then records nothing and the
     * passes after it read the scene colour directly.
     */
    struct motion_blur_settings
    {
        bool enabled{false};

        /// Shutter scale: the fraction of one frame's motion the blur
        /// spans. 0.5 is a 180-degree shutter, 1 smears across the whole
        /// frame-to-frame motion. The motion vectors are per frame, so a
        /// higher frame rate blurs less, as a real shutter would.
        float intensity{0.5f};

        /// Taps along each pixel's motion vector; clamped to [2, 32] by
        /// the pass. A per-pixel offset turns a low count's banding into
        /// noise.
        int samples{8};

        /// Longest blur, in pixels, a single pixel's motion may produce.
        float max_radius{32.0f};
    };

    /**
     * @brief Whether @p settings make @ref motion_blur_pass draw at all:
     *        enabled, with a positive shutter scale and radius.
     */
    inline bool motion_blur_active(const motion_blur_settings& settings)
    {
        return settings.enabled && settings.intensity > 0.0f && settings.max_radius > 0.0f;
    }

    /**
     * @brief How many rings of taps @ref depth_of_field_pass gathers each
     *        half-resolution pixel's blur from (see
     *        @ref depth_of_field_rings_for).
     *
     * The startup settings name it as @c depth_of_field_quality (low,
     * medium, high), which the renderer maps onto these.
     */
    enum class depth_of_field_quality : int
    {
        /// Two rings around the centre: 25 taps.
        low = 0,
        /// Three rings: 49 taps. The default.
        medium = 1,
        /// Four rings: 81 taps.
        high = 2,
    };

    /**
     * @brief Runtime-tunable depth of field (@ref post_settings::depth_of_field).
     *
     * What blurs, and how much, is the camera's: its lens
     * (@c camera::set_lens, @ref lens_settings) turns the effect on for its
     * view and gives the focus, the aperture and the focal length the blur
     * follows. These settings are the renderer's, for every camera: whether
     * a camera that asks for depth of field gets it at all, how finely the
     * blur is gathered, and how far it may spread. On by default, so a
     * camera's lens decides; with no lens asking, the pass draws nothing and
     * the image is exactly what it was without it.
     */
    struct depth_of_field_settings
    {
        bool enabled{true};

        /// The rings of taps per half-resolution pixel.
        depth_of_field_quality quality{depth_of_field_quality::medium};

        /// The largest blur radius, as a fraction of the image's height: a
        /// circle of confusion past it is drawn at it. Clamped to
        /// [@ref min_max_radius, @ref max_max_radius] by the pass.
        float max_radius{0.02f};

        /// The smallest @ref max_radius the pass draws with.
        static constexpr float min_max_radius = 0.001f;
        /// The largest @ref max_radius the pass draws with.
        static constexpr float max_max_radius = 0.05f;

        constexpr bool operator==(const depth_of_field_settings& other) const noexcept = default;
    };

    /**
     * @brief Runtime-tunable subsurface scattering (@ref post_settings::subsurface).
     *
     * The materials with a scattering profile (@c standard_material::set_subsurface_radius) scatter light under
     * their surface. While the diffusion runs (@ref subsurface_diffusion_active) they hand the
     * @ref subsurface_scattering_pass their diffuse and their specular light apart, and it blurs the diffuse
     * across the screen by each profile; otherwise each pre-integrates its scattering over its curvature. On by
     * default, at medium quality; a frame with no scattering material draws nothing in the pass.
     */
    struct subsurface_scattering_settings
    {
        bool enabled{true};

        /// The diffusion's taps, or @c low for the pre-integrated term alone.
        subsurface_scattering_level quality{subsurface_scattering_level::medium};

        constexpr bool operator==(const subsurface_scattering_settings& other) const noexcept = default;
    };

    /**
     * @brief Whether the screen-space diffusion runs for a view: @p settings enable it above the low quality,
     *        and the frame draws a material with a scattering profile (@p subsurface_draws).
     */
    inline bool subsurface_diffusion_active(const subsurface_scattering_settings& settings, bool subsurface_draws)
    {
        return settings.enabled && settings.quality != subsurface_scattering_level::low && subsurface_draws;
    }

    /** @brief The diffusion's taps along each of its two directions at @p quality (0 at @c low). */
    inline int subsurface_diffusion_taps(subsurface_scattering_level quality)
    {
        switch (quality)
        {
        case subsurface_scattering_level::low:
            return 0;
        case subsurface_scattering_level::medium:
            return 11;
        case subsurface_scattering_level::high:
            return 21;
        }
        return 0;
    }

    /**
     * @brief Runtime-tunable lens flare (@ref post_settings::lens_flare).
     *
     * How bright a camera's flare is is the camera's
     * (@c lens_settings::lens_flare); these settings are the renderer's, for
     * every camera: whether a camera that asks for a flare gets one at all,
     * and its shape. @ref bloom_pass draws it from the highlights its bright
     * pass keeps (above @ref bloom_settings::threshold), blurred by its
     * pyramid: along the line from each highlight through the image's
     * centre, a row of @ref ghost_count ghosts @ref ghost_spacing apart, and
     * a halo, a ring @ref halo_radius around the centre for a light at it,
     * each split into its colours by @ref dispersion, and adds them over the
     * HDR image. It runs while bloom is off too, the bright pass and the
     * pyramid then serving the flare alone. On by default, so the camera
     * decides; with no camera asking, the bloom pass draws exactly what it
     * did without it.
     */
    struct lens_flare_settings
    {
        bool enabled{true};

        /// Brightness, past bloom's threshold, a blurred highlight needs to
        /// flare, from 0 to @ref max_threshold: 0 flares all bloom keeps.
        float threshold{0.0f};

        /// Ghosts in the row, from 0 to @ref max_ghost_count.
        int ghost_count{4};

        /// The step from one ghost to the next, a fraction of the way from
        /// the highlight's mirror image to the image's centre, from 0 to 1.
        float ghost_spacing{0.35f};

        /// The halo's radius, in image heights, from 0 to
        /// @ref max_halo_radius.
        float halo_radius{0.45f};

        /// The halo's brightness beside the ghosts', from 0 (none) to
        /// @ref max_halo_strength.
        float halo_strength{0.5f};

        /// How far apart the red and the blue of each ghost and of the halo
        /// lie, in image heights, from 0 to @ref max_dispersion.
        float dispersion{0.004f};

        /// The highest @ref threshold the pass draws with.
        static constexpr float max_threshold = 64.0f;
        /// The most ghosts the pass draws.
        static constexpr int max_ghost_count = 8;
        /// The widest halo the pass draws.
        static constexpr float max_halo_radius = 1.0f;
        /// The brightest halo the pass draws.
        static constexpr float max_halo_strength = 4.0f;
        /// The widest dispersion the pass draws.
        static constexpr float max_dispersion = 0.05f;

        constexpr bool operator==(const lens_flare_settings& other) const noexcept = default;
    };

    /**
     * @brief Runtime-tunable chromatic aberration
     *        (@ref post_settings::chromatic_aberration).
     *
     * How far the colours part is the camera's
     * (@c lens_settings::chromatic_aberration); these settings are the
     * renderer's, for every camera, as for each of the film effects below:
     * whether a camera that asks for the effect gets it at all, and its
     * shape. @ref tonemap_pass draws the effects in the draw that maps the
     * image, so a camera that asks for none of them draws exactly what it
     * did without them. On by default, so the camera decides.
     *
     * The tonemap pass samples the HDR image @ref samples times along the
     * line from the image's centre through each pixel, red the nearest the
     * centre and blue the farthest, and weighs each sample's red, green and
     * blue by where it lies between them: three samples part the image into
     * a red, a green and a blue copy, and more smear it into a spectrum.
     */
    struct chromatic_aberration_settings
    {
        bool enabled{true};

        /// Samples along the line through each pixel, from
        /// @ref min_samples to @ref max_samples.
        int samples{3};

        /// The fewest samples the pass takes: red, green and blue.
        static constexpr int min_samples = 3;
        /// The most samples the pass takes.
        static constexpr int max_samples = 16;

        constexpr bool operator==(const chromatic_aberration_settings& other) const noexcept = default;
    };

    /**
     * @brief Runtime-tunable vignette (@ref post_settings::vignette).
     *
     * How dark the corners get is the camera's (@c lens_settings::vignette).
     * The darkening follows the distance from the image's centre, measured
     * so the corners lie at 1: it starts @ref smoothness short of the
     * corners and eases in to its full depth there. With @ref roundness 1
     * the distance is measured in pixels, so the darkening is round on the
     * screen; with 0 it is measured across the image's width and height
     * alike, so it follows the image's shape.
     */
    struct vignette_settings
    {
        bool enabled{true};

        /// How far in from the corners the darkening starts, in the
        /// distance that puts the corners at 1, from @ref min_smoothness to 1.
        float smoothness{0.6f};

        /// From 0, a darkening the shape of the image, to 1, a round one.
        float roundness{1.0f};

        /// The narrowest @ref smoothness the pass draws with.
        static constexpr float min_smoothness = 0.01f;

        constexpr bool operator==(const vignette_settings& other) const noexcept = default;
    };

    /**
     * @brief Runtime-tunable film grain (@ref post_settings::film_grain).
     *
     * How strong the grain is is the camera's (@c lens_settings::film_grain).
     * The grain is noise that changes every frame, in grains of @ref size
     * pixels, added to the displayed colour after the tonemap curve and the
     * colour grading, as on a print. @ref response keeps it from the
     * darkest and the brightest pixels, as film's grain shows most in its
     * mid-tones.
     */
    struct film_grain_settings
    {
        bool enabled{true};

        /// The size of a grain, in pixels of the output, from 1 to
        /// @ref max_size.
        float size{1.5f};

        /// From 0, grain alike over every brightness, to 1, grain only in
        /// the mid-tones and none in black or white.
        float response{0.8f};

        /// The largest grain the pass draws.
        static constexpr float max_size = 8.0f;

        constexpr bool operator==(const film_grain_settings& other) const noexcept = default;
    };

    /**
     * @brief Runtime-tunable sharpening (@ref post_settings::sharpen).
     *
     * How much the image is sharpened is the camera's
     * (@c lens_settings::sharpen). The pass compares each pixel's brightness
     * with its four neighbours' @ref radius pixels away, after the temporal
     * upscaler, and pushes it away from their mean, held to the range they
     * span so an edge does not ring; it sharpens the brightness alone, so no
     * colour fringes. A wider radius sharpens the softer detail of an image
     * upscaled from a lower render scale.
     */
    struct sharpen_settings
    {
        bool enabled{true};

        /// Distance of the neighbours, in pixels of the image, from
        /// @ref min_radius to @ref max_radius.
        float radius{1.0f};

        /// The nearest neighbours the pass compares with.
        static constexpr float min_radius = 0.5f;
        /// The farthest neighbours the pass compares with.
        static constexpr float max_radius = 2.0f;

        constexpr bool operator==(const sharpen_settings& other) const noexcept = default;
    };

    /**
     * @brief Runtime-tunable eye adaptation (@ref post_settings::auto_exposure).
     *
     * @ref auto_exposure_pass meters the HDR image tonemap is about to map
     * (the geometric mean of its luminance, reduced on the GPU), converts
     * it to EV100, clamps it to [@ref min_ev, @ref max_ev] and eases a
     * persistent adapted value toward it at @ref speed_up while the scene
     * brightens and @ref speed_down while it darkens. The exposure that
     * maps the adapted brightness to middle grey, raised by
     * @ref compensation stops, replaces @ref post_settings::exposure in
     * @ref tonemap_pass; while this is off the manual exposure applies.
     * The first metered frame after enabling snaps straight to the target
     * rather than easing in from a stale value.
     */
    struct auto_exposure_settings
    {
        bool enabled{false};

        /// Lowest scene brightness, in EV100, the metering follows: a
        /// darker scene is brightened only as far as this.
        float min_ev{-4.0f};

        /// Highest scene brightness, in EV100, the metering follows: a
        /// brighter scene is darkened only as far as this.
        float max_ev{16.0f};

        /// Adaptation rate, per second, of the exponential approach while
        /// the scene gets brighter (0 freezes it).
        float speed_up{3.0f};

        /// Adaptation rate, per second, while the scene gets darker.
        float speed_down{1.0f};

        /// Stops added on top of the adapted exposure (positive brightens).
        float compensation{0.0f};
    };

    /**
     * @brief Runtime-tunable post-processing chain parameters.
     *
     * Lives on @ref renderer (@ref renderer::set_post_settings /
     * @ref renderer::get_post_settings) and is copied into
     * @ref frame_context::post every @ref renderer::render so each post
     * pass can read the fields it owns and rewrite its own UBO only when a
     * value actually changed.
     *
     * The scene-wide fog medium is deliberately not part of this struct:
     * it stays on the existing @ref renderer::set_fog / @ref fog_settings
     * path the lit materials apply analytically. @ref volumetric only
     * tunes how @ref volumetric_fog_pass raymarches that same height-fog
     * medium in the post chain.
     *
     * @ref renderer::init seeds it from @c rendering_engine::post_process_settings (the
     * settings.json @c post section, the matching @c ALPHAENGINE_*
     * variables and command-line options), so the engine starts with the
     * persisted values; later changes live only in the renderer.
     */
    struct post_settings
    {
        /// Pre-curve exposure scale @ref tonemap_pass applies before the
        /// operator below, while @ref auto_exposure is off.
        float exposure{1.0f};

        /// Tonemap curve @ref tonemap_pass applies.
        tonemap_operator tonemap_op{tonemap_operator::aces};

        /// The screen-space ambient occlusion the scene is shaded with; a
        /// camera's own (@c camera::set_ambient_occlusion) replaces it for
        /// its view.
        ambient_occlusion_settings ambient_occlusion{};

        /// The screen-space reflections the lit materials trace.
        screen_space_reflection_settings screen_space_reflections{};

        volumetric_fog_settings volumetric{};

        /// The renderer's switch and quality of the depth of field a
        /// camera's lens asks for.
        depth_of_field_settings depth_of_field{};

        /// The scattering under the surfaces with a scattering profile.
        subsurface_scattering_settings subsurface{};

        motion_blur_settings motion_blur{};
        bloom_settings bloom{};

        /// The renderer's switch and shape of the lens flare a camera's lens
        /// asks for, which @ref bloom_pass draws.
        lens_flare_settings lens_flare{};

        auto_exposure_settings auto_exposure{};
        color_grading_settings grading{};

        /// The renderer's switches and shapes of the film effects a
        /// camera's lens asks for, which @ref tonemap_pass draws.
        chromatic_aberration_settings chromatic_aberration{};
        vignette_settings vignette{};
        film_grain_settings film_grain{};
        sharpen_settings sharpen{};

        taa_settings taa{};
        fxaa_settings fxaa{};
    };
} // namespace rendering_engine
