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
    };

    /**
     * @brief The backend the engine brings up when nothing asks for another, and in place of one the build lacks
     *        (with a warning): Metal where the build has it (Apple platforms), else Vulkan where it has that, else
     *        Direct3D 12 (cmake/features.cmake).
     */
#if ALPHA_WITH_METAL
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::metal;
#elif ALPHA_WITH_VULKAN
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::vulkan;
#else
    inline constexpr graphics_backend default_graphics_backend = graphics_backend::d3d12;
#endif

    /** @brief The lowercase name of @p backend (`vulkan`, `d3d12`, `metal`). */
    ALPHA_API const char* graphics_backend_name(graphics_backend backend) noexcept;

    /** @brief The adapter the Direct3D 12 backend renders on (@ref graphics_settings::d3d12_adapter). */
    enum class d3d12_adapter
    {
        hardware, /**< The highest-performance hardware adapter. */
        warp,     /**< WARP, Windows' software rasterizer, for a machine with no GPU. */
    };

    /** @brief The lowercase name of @p adapter (`hardware`, `warp`). */
    ALPHA_API const char* d3d12_adapter_name(d3d12_adapter adapter) noexcept;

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

    /** @brief GPU backend configuration. */
    struct graphics_settings
    {
        /** @brief GPU backend the engine brings up at startup. Read once during @ref runtime::engine construction. */
        graphics_backend backend{default_graphics_backend};

        /** @brief The adapter the Direct3D 12 backend renders on; read once, at device creation. */
        d3d12_adapter adapter{d3d12_adapter::hardware};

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

        /** @brief Bounds of @ref render_scale. */
        static constexpr float min_render_scale = 0.25f;
        static constexpr float max_render_scale = 1.0f;

        /**
         * @brief The scene's render resolution as a fraction of the output resolution, @ref min_render_scale to 1.
         *
         * Below 1 the scene, the depth pre-pass, the skybox, the velocity pass and the volumetric fog render
         * @c render_scale times the drawable's width and height, and the temporal upscaler (the built-in temporal
         * AA, @ref rendering_engine::temporal_upscaler) resolves that image, with its depth, motion vectors and
         * jitter, to the output resolution the rest of the post chain runs at. With temporal AA off the tonemap
         * stretches the scene image bilinearly instead. Read once during rendering-engine init.
         */
        float render_scale{1.0f};

        /**
         * @brief Whether the scene starts with the depth pre-pass enabled.
         *
         * When on, @ref rendering_engine::depth_prepass lays the opaque queue's depth into the scene target
         * front-to-back through each material's vertex stage alone, and the scene pass then loads that depth and
         * shades every pre-passed surface with depth writes off and a less-or-equal test, so each covered pixel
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
