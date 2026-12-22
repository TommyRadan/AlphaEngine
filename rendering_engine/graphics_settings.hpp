// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file graphics_settings.hpp
 * @brief GPU backend / renderer configuration and its `settings.json` / `ALPHAENGINE_*` / command-line surface.
 */

#pragma once

#include <alpha/config.hpp>
#include <core/export.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    /** @brief GPU backend selected by @ref graphics_settings. */
    enum class graphics_backend
    {
        vulkan, /**< Vulkan. */
        d3d12,  /**< Direct3D 12, on Windows. */
        metal,  /**< Metal, on Apple platforms. */
        null,   /**< No GPU: a headless engine (a dedicated server), which draws nothing. */
        webgpu, /**< WebGPU, on native Dawn (a build with ALPHAENGINE_WITH_WEBGPU). */
    };

    /**
     * @brief The backend the engine brings up when nothing asks for another, and in place of one the build lacks
     *        (with a warning): Metal where the build has it (Apple platforms), else Vulkan where it has that, else
     *        Direct3D 12 where it has that, else WebGPU where it has that (the web build), else the null backend,
     *        headless, in a build with no GPU backend (cmake/features.cmake).
     */
#if ALPHA_WITH_METAL
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::metal;
#elif ALPHA_WITH_VULKAN
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::vulkan;
#elif ALPHA_WITH_D3D12
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::d3d12;
#elif ALPHA_WITH_WEBGPU
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::webgpu;
#else
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::null;
#endif

    /** @brief The lowercase name of @p backend (`vulkan`, `d3d12`, `metal`, `webgpu`, `null`). */
    ALPHA_API const char* graphics_backend_name(graphics_backend backend) noexcept;

    /** @brief The adapter the Direct3D 12 backend renders on (@ref graphics_settings::d3d12_adapter). */
    enum class d3d12_adapter
    {
        hardware, /**< The highest-performance hardware adapter. */
        warp,     /**< WARP, Windows' software rasterizer, for a machine with no GPU. */
    };

    /** @brief The lowercase name of @p adapter (`hardware`, `warp`). */
    ALPHA_API const char* d3d12_adapter_name(d3d12_adapter adapter) noexcept;

    /** @brief What the WebGPU backend's device asks of its adapter (@ref graphics_settings::webgpu_limits). */
    enum class webgpu_limits
    {
        adapter, /**< Every limit the adapter has and the optional features the engine uses. */
        desktop, /**< The desktop tier's limits (gpu::webgpu_desktop_stage_limits) and the optional features. */
        core,    /**< WebGPU's default limits and no optional feature: what any browser's WebGPU gives. */
    };

    /** @brief The lowercase name of @p limits (`adapter`, `desktop`, `core`). */
    ALPHA_API const char* webgpu_limits_name(webgpu_limits limits) noexcept;

    /** @brief The lowercase name of @p mode (`auto`, `off`, `on`, `gpu`). */
    ALPHA_API const char* debug_layer_mode_name(gpu::debug_layer_mode mode) noexcept;

    /** @brief Where the passes that can run on the async compute queue run (@ref graphics_settings). */
    enum class async_compute_mode
    {
        automatic, /**< On the async compute queue when the device has one of its own, in place otherwise. */
        on,        /**< Always as async work, on the graphics queue when the device has no other. */
        off,       /**< In place, on the graphics queue. */
    };

    /** @brief The lowercase name of @p mode (`auto`, `on`, `off`). */
    ALPHA_API const char* async_compute_mode_name(async_compute_mode mode) noexcept;

    /** @brief How the reference path tracer finds what a ray meets (@ref graphics_settings::path_tracer_traversal). */
    enum class path_tracer_traversal_mode
    {
        automatic, /**< The hardware ray-tracing scene where the device has ray queries, the software hierarchy
                      otherwise. */
        software,  /**< The software hierarchy built on the CPU, on every device with compute. */
        hardware,  /**< The hardware ray-tracing scene; without ray queries, the software hierarchy with a warning. */
    };

    /** @brief The lowercase name of @p traversal (`auto`, `software`, `hardware`). */
    ALPHA_API const char* path_tracer_traversal_name(path_tracer_traversal_mode traversal) noexcept;

    /** @brief How the frame is encoded for the display (@ref graphics_settings::hdr_output). */
    enum class hdr_output_mode
    {
        off,       /**< SDR, the frame written straight into the swapchain as it always is. */
        automatic, /**< HDR10, else scRGB, while the display's HDR mode is on; SDR otherwise. */
        hdr10,     /**< HDR10 (PQ, Rec. 2020) where the display offers it, SDR otherwise. */
        scrgb,     /**< scRGB (linear, Rec. 709) where the display offers it, SDR otherwise. */
    };

    /** @brief The lowercase name of @p mode (`off`, `auto`, `hdr10`, `scrgb`). */
    ALPHA_API const char* hdr_output_mode_name(hdr_output_mode mode) noexcept;

    /** @brief Where the diffuse indirect light comes from (@ref graphics_settings::global_illumination). */
    enum class global_illumination_mode
    {
        baked,   /**< Lightmaps, irradiance volumes and the environment, as baked or updated. */
        dynamic, /**< The surface cache and the traces that read it, with no bake. */
    };

    /** @brief The lowercase name of @p mode (`baked`, `dynamic`). */
    ALPHA_API const char* global_illumination_mode_name(global_illumination_mode mode) noexcept;

    /** @brief The temporal upscaler that resolves the scene to the output resolution (@ref graphics_settings). */
    enum class upscaler_kind
    {
        taa,  /**< The engine's temporal anti-aliasing (@ref rendering_engine::taa_pass). */
        fsr2, /**< AMD FidelityFX Super Resolution 2. */
    };

    /** @brief The lowercase name of @p upscaler (`taa`, `fsr2`). */
    ALPHA_API const char* upscaler_kind_name(upscaler_kind upscaler) noexcept;

    /** @brief The frame generator frame generation runs (@ref graphics_settings::frame_generator). */
    enum class frame_generator_kind
    {
        automatic, /**< The engine's own, where the device runs it. */
        copy,      /**< The rendered image again, for tests and smoke runs of the frame generation path. */
    };

    /** @brief The lowercase name of @p generator (`auto`, `copy`). */
    ALPHA_API const char* frame_generator_kind_name(frame_generator_kind generator) noexcept;

    /** @brief The render-scale presets of @ref graphics_settings::upscaler_quality, after FSR 2's quality modes. */
    enum class upscaler_quality_mode
    {
        native,            /**< 1: the scene renders at the output resolution. */
        quality,           /**< 0.67, FSR 2's 1.5x. */
        balanced,          /**< 0.59, 1.7x. */
        performance,       /**< 0.5, 2x. */
        ultra_performance, /**< 0.33, 3x. */
    };

    /** @brief The lowercase name of @p quality (`native`, `quality`, `balanced`, `performance`,
     *         `ultra_performance`). */
    ALPHA_API const char* upscaler_quality_mode_name(upscaler_quality_mode quality) noexcept;

    /** @brief GPU backend configuration. */
    struct graphics_settings
    {
        /** @brief GPU backend the engine brings up at startup. Read once during @ref runtime::engine construction. */
        graphics_backend backend{default_graphics_backend};

        /** @brief The adapter the Direct3D 12 backend renders on; read once, at device creation. */
        d3d12_adapter adapter{d3d12_adapter::hardware};

        /**
         * @brief What the native WebGPU backend's device asks of its adapter; read once, at device creation. `desktop`
         *        holds a desktop run to the tier a page asks for, each limit clamped to the adapter's, and `core` to
         *        the tier any browser's WebGPU guarantees, with no optional feature; a page asks for its device
         *        itself (`cmake/web/webgpu.js`).
         */
        webgpu_limits webgpu_device_limits{webgpu_limits::adapter};

        /**
         * @brief Whether the game supports a device below the full lit path's limits
         *        (@c render_feature::full_lit_path), such as a phone's browser at WebGPU's default ones.
         *
         * Such a device lights the scene on the reduced path, which leaves out the features the render feature plan
         * lists for it: ray-traced shadows and reflections, dynamic global illumination, screen-space reflections, the
         * distance field's shadows, decals, light functions, light profiles, and the maps of a standard material's glTF
         * extensions where it has more maps than fit. The surfaces estimate the atmosphere's air in front of them. A
         * game that looks right without them turns this on in its project's settings. Off, the default, the game
         * refuses to start there and says why. A device at or above the limits draws the full path whatever this says.
         * Read once during rendering-engine init.
         */
        bool reduced_lit_path{false};

        /**
         * @brief The Direct3D 12 debug layer: `auto` turns it on in Debug builds, `gpu` adds GPU-based
         *        validation. Its messages reach the log as errors and warnings. Read once, at device creation.
         */
        gpu::debug_layer_mode debug_layer{gpu::debug_layer_mode::automatic};

        /**
         * @brief Whether temporal anti-aliasing is enabled.
         *
         * When on, the scene pass jitters the projection matrix with a
         * Halton sub-pixel sequence and the @ref rendering_engine::taa_pass
         * accumulates the jittered frames into a stable, supersampled image
         * (a neighbourhood variance clip keeps moving content from
         * ghosting). The value temporal AA starts with: the renderer
         * switches it at runtime (@c renderer::set_post_settings,
         * @c post_settings::taa).
         */
        bool temporal_aa{true};

        /**
         * @brief The temporal upscaler that resolves the scene to the output resolution: `taa`, the engine's
         *        temporal AA, or `fsr2`, AMD FidelityFX Super Resolution 2.
         *
         * The renderer runs the one named when the build has it and the device can run it, and temporal AA in
         * its place otherwise, saying why in one warning (@c rendering_engine::select_upscaler): FSR 2 needs
         * compute and storage images it reads back and updates atomically, which the Metal backend lacks.
         *
         * The upscaler that runs decides the surface textures' level-of-detail bias
         * (@c rendering_engine::upscaler_mip_bias) once, at init, and their samplers keep it for the session:
         * temporal AA off while `fsr2` runs, from the start (@ref temporal_aa) or switched off at runtime
         * (@c post_settings::taa), keeps FSR 2's sharper bias on textures nothing then accumulates. Read once
         * during rendering-engine init.
         */
        upscaler_kind upscaler{upscaler_kind::taa};

        /**
         * @brief The render-scale preset the scene renders at while @ref render_scale is 0: `native` (1),
         *        `quality` (0.67), `balanced` (0.59), `performance` (0.5) or `ultra_performance` (0.33). Read once
         *        during rendering-engine init.
         */
        upscaler_quality_mode upscaler_quality{upscaler_quality_mode::native};

        /** @brief Bounds of a set @ref render_scale. */
        static constexpr float min_render_scale = 0.25f;
        static constexpr float max_render_scale = 1.0f;

        /**
         * @brief The scene's render resolution as a fraction of the output resolution: 0, the default, to follow
         *        @ref upscaler_quality, or @ref min_render_scale to 1.
         *
         * Below 1 the scene, the depth pre-pass, the skybox, the velocity pass and the volumetric fog render
         * the render scale times the drawable's width and height, and the temporal upscaler (the built-in
         * temporal AA, @ref rendering_engine::temporal_upscaler) resolves that image, with its depth, motion
         * vectors and jitter, to the output resolution the rest of the post chain runs at. With temporal AA off
         * the tonemap stretches the scene image bilinearly instead.
         *
         * A value above 0 is set explicitly and wins over @ref upscaler_quality's preset. 0 is no value, as a
         * camera's render scale of 0 is the renderer's, so the default follows the preset and a settings layer
         * can write 0 to hand a scale a lower layer set back to it. A set value below @ref min_render_scale is
         * raised to it, with a warning. The renderer runs at @c rendering_engine::effective_render_scale of these
         * settings. Read once during rendering-engine init.
         */
        float render_scale{0.0f};

        /**
         * @brief Whether the scene starts with the depth pre-pass enabled.
         *
         * When on, @ref rendering_engine::depth_prepass lays the opaque queue's depth into the scene target
         * front-to-back through each material's vertex stage alone, and the scene pass then loads that depth and
         * shades every pre-passed surface with depth writes off and a nearer-or-equal test, so each covered pixel
         * is shaded once. Off by default. Seeds @c rendering_engine::renderer at init; toggled at runtime with
         * @c renderer::set_depth_prepass.
         */
        bool depth_prepass{false};

        /**
         * @brief Whether the scene and shadow passes cull their batchable draws on the GPU.
         *
         * When on, the scene pass and the shadow passes hand their opaque, indexed draws to a compute pass that
         * tests them against each view (and, for the scene without the depth pre-pass, against a depth pyramid
         * of what the frame drew first: two-phase occlusion culling) and draws each run of draws that binds the
         * same state as one draw-count indirect call (@c rendering_engine::gpu_culling). On by default; a device
         * without compute or indirect draws draws directly whatever this says.
         */
        bool gpu_culling{true};

        /**
         * @brief Whether the GPU culling culls a mesh's clusters one by one.
         *
         * With @ref gpu_culling, a placed, rigid mesh drawn at its full level of detail whose geometry has clusters
         * (cooked models, @c assets::mesh_data::clusters) is culled cluster by cluster: each cluster against the
         * view's frustum, its backface cone and the depth pyramid, and each one kept drawn as an indirect record of
         * its own, so a large mesh draws only the parts of it in view. Off, such a mesh is culled whole, as any
         * other draw is. On by default.
         */
        bool cluster_culling{true};

        /**
         * @brief Whether the clusters @ref cluster_culling keeps are drawn through mesh shaders where the device has
         *        them (@c gpu::device_features::mesh_shader): the standard material's mesh pipeline draws each kept
         *        cluster as a mesh workgroup, a batch as one mesh-task launch. Off, or on a device without them,
         *        each kept cluster is an indirect draw of its own. On by default.
         */
        bool mesh_shaders{true};

        /** @brief Upper bound of @ref anisotropy, the most samples any desktop GPU's anisotropic filter takes. */
        static constexpr unsigned int max_anisotropy = 16;

        /**
         * @brief Anisotropic-filtering level of surface textures (material maps and image assets), 1 to
         *        @ref max_anisotropy; 1 turns it off.
         *
         * The most samples the texture filter takes along the major axis of a texel footprint, which keeps floors,
         * roads and walls seen at grazing angles sharp instead of blurring them into a lower mip. Clamped to the
         * device's limit, and off on a device that does not grant the feature. Read once after
         * @ref rendering_engine::gpu::device::init (see @c gpu::device::set_texture_anisotropy).
         */
        unsigned int anisotropy{8};

        /** @brief Upper bound of @ref frames_in_flight: the most frames the GPU device keeps in flight. */
        static constexpr unsigned int max_frames_in_flight = gpu::max_frames_in_flight;

        /**
         * @brief Frames the Vulkan backend may have in flight at once, 1 to @ref max_frames_in_flight.
         *
         * At 1 the CPU waits for each frame's GPU work before recording the next; at 2 it records frame N+1
         * while the GPU still draws frame N, and every host-written buffer is double-buffered by the device so
         * the two never touch the same memory. Read once during @ref rendering_engine::gpu::device::init.
         */
        unsigned int frames_in_flight{2};

        /** @brief Upper bound of @ref headless_frame_rate. */
        static constexpr unsigned int max_headless_frame_rate = 1000;

        /**
         * @brief Frames a second a headless engine (@ref graphics_backend::null) runs at, 1 to
         *        @ref max_headless_frame_rate, or 0 to run as fast as it can.
         *
         * With no swapchain to pace its frames, the engine sleeps out the rest of each frame's share of a second
         * instead, so a dedicated server ticks its game and its network at a steady rate without spinning a core.
         */
        unsigned int headless_frame_rate{60};

        /**
         * @brief Draw count above which the scene pass records a frame's draws in parallel, and the fewest
         *        draws one recording chunk holds.
         *
         * On the Vulkan backend a scene pass (or depth pre-pass) whose sorted draw list holds more than this
         * many draws is split into contiguous chunks of at least this many draws — at most one per recording
         * thread, the job pool's workers plus the main thread — and every chunk is recorded into its own
         * secondary command buffer at once; at or below it the pass records serially, so the fork-join
         * overhead is only paid where it is amortised. 0 disables the parallel path. Read once during
         * rendering-engine init.
         */
        unsigned int parallel_draw_threshold{512};

        /**
         * @brief Whether a tools build draws the ground grid (@c renderer::editor_grid) from the first frame.
         *
         * Off by default, so a game run with no tool draws what a Release build does; a tool that shows the grid
         * (its Helpers panel) turns it on itself with @c infinite_grid::set_visible. Only tools builds (Debug and
         * Development) have a grid: elsewhere the setting does nothing. Read once during rendering-engine init.
         */
        bool ground_grid{false};

        /**
         * @brief Whether the sun's shadow is ray traced, on a device with ray queries.
         *
         * When on and the device has them (@c gpu::device_features::ray_query), the renderer builds the scene's
         * acceleration structures each frame (@c rendering_engine::ray_tracing_scene) and the ray-traced shadow pass
         * traces one ray per pixel toward the shadow-casting directional light, which the lit materials take in
         * place of the cascaded shadow maps' lookup (@c rendering_engine::ray_traced_shadow_pass); the depth
         * pre-pass then runs on every view. Without ray queries the renderer warns once and keeps the shadow maps.
         * Off by default. Read once during rendering-engine init.
         */
        bool ray_traced_shadows{false};

        /**
         * @brief Whether the view's reflections are ray traced, on a device with ray queries.
         *
         * When on and the device has them (@c gpu::device_features::ray_query), the renderer builds the scene's
         * acceleration structures with their surfaces each frame and the ray-traced reflection pass traces one
         * GGX-sampled ray per pixel below its roughness cutoff and denoises it, which the lit materials take in place
         * of the screen-space reflections (@c rendering_engine::ray_traced_reflection_pass); the depth pre-pass then
         * draws the surface target on every view. Without ray queries the renderer warns once and the reflections
         * stay as they are. Off by default. Read once during rendering-engine init.
         */
        bool ray_traced_reflections{false};

        /**
         * @brief Whether the renderer keeps a global distance field around the camera.
         *
         * When on and the device has compute, the asset cache builds a signed distance field for every rigid mesh
         * that arrives without one (the cook gives cooked models theirs), the renderer places those fields in an atlas
         * and composes a clipmap of the distance to the placed meshes around the primary view's camera each frame,
         * a budget of chunks at a time (@c rendering_engine::global_distance_field_volume), and publishes it to every
         * view for the passes that read it. Off by default. Read once during rendering-engine init.
         */
        bool distance_fields{false};

        /** @brief The fewest bricks @ref distance_field_bricks takes. */
        static constexpr uint32_t min_distance_field_bricks = 256;
        /** @brief The most bricks @ref distance_field_bricks takes. */
        static constexpr uint32_t max_distance_field_bricks = 1u << 20;

        /**
         * @brief The bricks of 8x8x8 samples the distance field atlas's pool holds, 512 bytes each; a mesh whose field
         *        does not fit adds nothing to the global distance field. Read once during rendering-engine init.
         */
        uint32_t distance_field_bricks{16384};

        /**
         * @brief Whether the global distance field's debug view draws over the image from the first frame (tools
         *        builds, with @ref distance_fields on).
         */
        bool distance_field_debug{false};

        /**
         * @brief Whether the surface cache's radiance atlas draws over a corner of the image from the first frame
         *        (tools builds, with @ref global_illumination @c dynamic).
         */
        bool surface_cache_debug{false};

        /**
         * @brief Whether the ambient occlusion traces cones through the global distance field past the screen-space
         *        occlusion's reach (@c rendering_engine::distance_field_lighting_pass), with @ref distance_fields on;
         *        the depth pre-pass then runs on every view. Off by default. Read once during rendering-engine init.
         */
        bool distance_field_ao{false};

        /**
         * @brief Whether the sun casts a soft shadow, marched through the global distance field, beyond the shadow
         *        maps' reach (@c rendering_engine::distance_field_lighting_pass), with @ref distance_fields on and no
         *        ray-traced shadow; the depth pre-pass then runs on every view. Off by default. Read once during
         *        rendering-engine init.
         */
        bool distance_field_shadows{false};

        /**
         * @brief Whether the scene's opaque surfaces shade at a coarser rate where the picture is flat, dark or moving,
         *        on a device that reads a shading rate image.
         *
         * When on and the device has it (@c gpu::device_features::shading_rate_image: Vulkan's attachment fragment
         * shading rate, Direct3D 12's variable shading rate tier 2), the variable-rate shading pass classifies each
         * tile of the previous frame's image (@c rendering_engine::variable_rate_shading_pass,
         * rendering_engine/variable_rate_shading.hpp) and the scene pass's opaque, not alpha-tested draws take their
         * rate from it; the rest shade at full rate. On a device with rasterization rate maps in its place (Metal),
         * the classification is collapsed to columns and rows and the opaque queue draws through that map, resolved
         * into the scene colour and depth before the rest. Without either (WebGPU, lavapipe) everything shades at
         * full rate and the renderer says so once. Off by default. Read once during rendering-engine init.
         */
        bool variable_rate_shading{false};

        /**
         * @brief Whether a tools build tints the picture by the variable shading rate of each tile (yellow, orange and
         *        red as it coarsens), while @ref variable_rate_shading runs. Off by default; read once during
         *        rendering-engine init.
         */
        bool variable_rate_shading_overlay{false};

        /**
         * @brief Whether the depth pre-pass draws the surface target on every view, whether or not a pass reads it.
         *
         * The surface target (@c rendering_engine/passes/surface_target.hpp: each pixel's normal and roughness) is
         * drawn while a pass that traces from the view's surfaces asks for it; this draws it always, for a tool's
         * view of it or a check of its pipelines. Off by default. Read once during rendering-engine init.
         */
        bool surface_target{false};

        /**
         * @brief Whether the dynamic irradiance volumes update their probes, on a device with ray queries.
         *
         * When on and the device has them, the renderer updates the probes of every irradiance volume marked
         * dynamic (@c runtime::irradiance_volume_component::dynamic) by tracing rays through the scene's acceleration
         * structures, @ref dynamic_gi_probe_budget probes a frame (@c rendering_engine::dynamic_irradiance_pass), so
         * the light they give follows the lights and the scene as they change. Off, or without ray queries, a dynamic
         * volume lights with its baked probes, if it has any. On by default. Read once during rendering-engine init.
         */
        bool dynamic_gi{true};

        /**
         * @brief The most probes of the dynamic irradiance volumes updated a frame, 1 to 65536, shared among the
         *        volumes (@c rendering_engine::share_probe_budget); 256 by default. Read once during rendering-engine
         *        init.
         */
        unsigned int dynamic_gi_probe_budget{256};

        /**
         * @brief Where the diffuse indirect light comes from.
         *
         * @c baked, the default, keeps lightmaps, irradiance volumes and the environment. @c dynamic, on a device with
         * compute, keeps a surface cache of the placed, rigid meshes: the asset cache places surface cards on every
         * mesh that arrives without them (the cook gives cooked models theirs), and the renderer captures each card of
         * each mesh proxy into an atlas of albedo, normal, emission and depth, @ref surface_cache_capture_budget cards
         * a frame (@c rendering_engine::surface_cache), lights them and lights each view from screen probes traced
         * into it (@c rendering_engine::screen_probe_pass), through the ray-tracing scene on a device with ray queries
         * and through the global distance field elsewhere (@ref screen_probes_distance_field). While the probes run,
         * the lightmaps and the irradiance volumes' baked probes do not feed the diffuse light; the dynamic
         * irradiance volumes (@ref dynamic_gi) still do where the probes hold no pixel. On a device without compute
         * the lighting stays baked. Read once during rendering-engine init.
         */
        global_illumination_mode global_illumination{global_illumination_mode::baked};

        /** @brief The smallest and the largest edge @ref surface_cache_resolution takes. */
        static constexpr uint32_t min_surface_cache_resolution = 256;
        static constexpr uint32_t max_surface_cache_resolution = 8192;

        /**
         * @brief The edge of the surface cache's square atlas in texels, rounded down to a power of two; 1024 by
         *        default (24 MiB). Read once during rendering-engine init.
         */
        uint32_t surface_cache_resolution{1024};

        /** @brief The most cards @ref surface_cache_capture_budget takes. */
        static constexpr uint32_t max_surface_cache_capture_budget = 4096;

        /**
         * @brief The most surface cards captured into the surface cache a frame, nearest the camera first; 64 by
         *        default. Read once during rendering-engine init.
         */
        uint32_t surface_cache_capture_budget{64};

        /** @brief The most cards @ref surface_cache_lighting_budget takes. */
        static constexpr uint32_t max_surface_cache_lighting_budget = 4096;

        /**
         * @brief The most surface cards lit again a frame (@c rendering_engine::surface_cache_lighting_schedule):
         *        those never lit first, then those whose proxy moved, then those lit longest ago; 64 by default. Read
         *        once during rendering-engine init.
         */
        uint32_t surface_cache_lighting_budget{64};

        /** @brief The most paths a pixel of @ref path_tracer accumulates. */
        static constexpr unsigned int max_path_tracer_samples = 1u << 20;

        /**
         * @brief The paths each pixel of the reference path tracer accumulates, 0 (the default) for none.
         *
         * Above 0, on a device with compute, the view's scene colour is path traced from its camera through the
         * world's placed, rigid meshes (@c rendering_engine::path_tracer_pass), a path a pixel a frame until each
         * holds this many, restarted whenever the scene, the lights, the sky or the camera change, and the post
         * chain tonemaps it as usual, so @c --screenshot captures the reference. The asset cache keeps each mesh's
         * triangles on the CPU's side while it runs. Read once during rendering-engine init.
         */
        unsigned int path_tracer{0};

        /**
         * @brief How the path tracer finds what a ray meets: the hardware ray-tracing scene where the device has ray
         *        queries (@c auto, the default), or the software hierarchy on every device (@c software), which both
         *        trace the same image; @c hardware asks for the first. Read once during rendering-engine init.
         */
        path_tracer_traversal_mode path_tracer_traversal{path_tracer_traversal_mode::automatic};

        /**
         * @brief Whether the path tracer reads its materials' maps from a
         *        texture array they are resampled into
         *        (@c path_tracing_map_array) even on a device with the
         *        bindless tier, where it reads them through the tables
         *        otherwise; off by default, so the two can be compared. Read
         *        once during rendering-engine init.
         */
        bool path_tracer_map_array{false};

        /**
         * @brief Whether the screen probes of dynamic global illumination trace through the global distance field
         *        even on a device with ray queries, as they do on one without (@c rendering_engine::screen_probe_pass);
         *        off by default. Read once during rendering-engine init.
         */
        bool screen_probes_distance_field{false};

        /** @brief Upper bound of @ref local_light_budget. */
        static constexpr unsigned int max_local_light_budget = 65536;

        /**
         * @brief The most point and spot lights one view shades with, 1 to @ref max_local_light_budget.
         *
         * Each frame the renderer culls the local lights whose reach lies outside the camera frustum and, when
         * more than this many remain, keeps the most relevant ones (by power and distance to the eye; see
         * @c rendering_engine::light_relevance). The scene pass sizes its light storage buffer for it. Read once
         * during rendering-engine init.
         */
        unsigned int local_light_budget{1024};

        /** @brief Bounds of @ref reflection_probe_resolution and @ref reflection_probe_budget. */
        static constexpr unsigned int min_reflection_probe_resolution = 16;
        static constexpr unsigned int max_reflection_probe_resolution = 1024;
        static constexpr unsigned int max_reflection_probe_budget = 256;

        /**
         * @brief Texels across a local reflection probe's capture, a cube face's and its layer of the atlas, 16
         *        to 1024. Read once during rendering-engine init.
         */
        unsigned int reflection_probe_resolution{128};

        /**
         * @brief The most local reflection probes the atlas holds, 1 to @ref max_reflection_probe_budget; a probe
         *        past them waits for one to go and is neither captured nor blended. Read once during
         *        rendering-engine init.
         */
        unsigned int reflection_probe_budget{16};

        /** @brief Upper bound of @ref decal_budget (@c rendering_engine::max_decal_budget). */
        static constexpr unsigned int max_decal_budget = 4096;

        /**
         * @brief The most decals one view draws, 1 to @ref max_decal_budget.
         *
         * Each frame the renderer culls the decals whose box lies outside the camera frustum or past their fade
         * distance and, when more than this many remain, keeps the ones nearest the eye; the light clusters list
         * at most 128 of them each. Read once during rendering-engine init.
         */
        unsigned int decal_budget{256};

        /** @brief Bounds of @ref particle_budget. */
        static constexpr unsigned int min_particle_budget = 4096;
        static constexpr unsigned int max_particle_budget = 1u << 22;

        /**
         * @brief The particles every playing effect shares, @ref min_particle_budget to @ref max_particle_budget:
         *        the size of the renderer's particle buffer (@c rendering_engine::particle_system), 48 bytes a
         *        particle. Each emitter of an effect takes its @c max_particles of it while the effect plays; an
         *        effect that finds no room is not drawn until room frees up. Read once during rendering-engine init.
         */
        unsigned int particle_budget{262144};

        /** @brief Bounds of @ref decal_atlas_size. */
        static constexpr unsigned int min_decal_atlas_size = 64;
        static constexpr unsigned int max_decal_atlas_size = 2048;

        /**
         * @brief The width and height, in texels, of a layer of the decal atlas, which every decal's maps are
         *        resampled into (@c rendering_engine::decal_atlas), rounded down to a power of two. Read once during
         *        rendering-engine init.
         */
        unsigned int decal_atlas_size{512};

        /** @brief Bounds of @ref lightmap_page_size. */
        static constexpr unsigned int min_lightmap_page_size = 64;
        static constexpr unsigned int max_lightmap_page_size = 4096;

        /**
         * @brief The width and height, in texels, of a page of the lightmap array every drawn lightmap is uploaded
         *        into (@c rendering_engine::baked_lighting), rounded down to a power of two: the largest lightmap the
         *        renderer draws. Read once during rendering-engine init.
         */
        unsigned int lightmap_page_size{1024};

        /** @brief Upper bound of @ref lightmap_pages. */
        static constexpr unsigned int max_lightmap_pages = 64;

        /**
         * @brief The most lightmaps drawn at once, 1 to @ref max_lightmap_pages: the pages of the lightmap array,
         *        created when a drawn mesh first names a lightmap. Read once during rendering-engine init.
         */
        unsigned int lightmap_pages{4};

        /**
         * @brief How the frame is encoded for the display. With anything but @ref hdr_output_mode::off the post
         *        chain, the UI and the tool overlays draw into a composition target, and a display output pass
         *        encodes it for the swapchain in the encoding the device presents in (rendering_engine/
         *        display_output.hpp); a display without the encoding leaves the swapchain in SDR, and the pass
         *        then clamps to SDR white. Read every frame, so a change applies from the next one.
         */
        hdr_output_mode hdr_output{hdr_output_mode::off};

        /** @brief Upper bound of @ref paper_white. */
        static constexpr float max_paper_white = 10000.0f;

        /**
         * @brief The luminance, in nits, of SDR white in HDR output: the brightness of the UI and of the
         *        tonemapped image's white. 0 takes the display's SDR white level where the platform reports one,
         *        else 200. Read every frame.
         */
        float paper_white{0.0f};

        /** @brief Upper bound of @ref hdr_peak. */
        static constexpr float max_hdr_peak = 10000.0f;

        /**
         * @brief The brightest the tonemapper takes a highlight in HDR output, in nits: the scene maps up to it over
         *        the paper white, and the HDR10 metadata names it. 0 takes the display's peak luminance where the
         *        platform reports one, else 1000. Read every frame.
         */
        float hdr_peak{0.0f};

        /** @brief Upper bound of @ref lod_error_pixels. */
        static constexpr float max_lod_error_pixels = 64.0f;

        /**
         * @brief The most simplification error, in pixels, a mesh's level of
         *        detail may show: each mesh with levels (a cooked model's)
         *        draws the coarsest level under it; 0 always draws the full level.
         */
        float lod_error_pixels{1.0f};

        /**
         * @brief Whether the renderer submits each frame as two command buffers instead of one.
         *
         * When on, the shadow and scene stages are recorded and submitted first and the post, UI and overlay
         * stages second, so a frame reaches the GPU in two queue submissions: the first that renders into the
         * swapchain image waits for its acquire, and the last signals its presentation. Off by default; it
         * exists to exercise the device's multi-submit frame, which the smoke run checks with it on. Read once
         * during rendering-engine init.
         */
        bool split_submit{false};

        /**
         * @brief Whether each frame presents a generated image before its rendered one, from the frame generator
         *        the renderer holds (@c rendering_engine::frame_generator, @c renderer::set_frame_generator), on a
         *        device that presents twice a frame; off by default. Where the device or the generator cannot, the
         *        renderer warns once and presents the rendered frames only (@c select_frame_generation). Read once
         *        during rendering-engine init.
         */
        bool frame_generation{false};

        /**
         * @brief The frame generator @ref frame_generation runs: `auto` (the default), the engine's own where the
         *        device runs it; or `copy`, which presents the rendered image twice, for tests and smoke runs of the
         *        frame generation path (the intermediate present, the double walk of the UI stages). Read once
         *        during rendering-engine init.
         */
        frame_generator_kind frame_generator{frame_generator_kind::automatic};

        /**
         * @brief Where the passes that can run on the async compute queue run (the light-cluster build).
         *
         * `auto` (the default) submits them to the device's async compute queue when it has one of its own and
         * records them in place otherwise; `on` submits them as async work even without one, on the graphics
         * queue with the same semaphores, which exercises the frame graph's cross-queue synchronisation on any
         * device; `off` records them in place. The frame renders the same either way. Read once during
         * rendering-engine init.
         */
        async_compute_mode async_compute{async_compute_mode::automatic};
    };
} // namespace rendering_engine
