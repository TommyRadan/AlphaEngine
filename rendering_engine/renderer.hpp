// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file renderer.hpp
 * @brief Top-level entry point for the rendering subsystem.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <core/subscription.hpp>
#include <rendering_engine/fog.hpp>
#include <rendering_engine/gpu/display.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu_profiler.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/passes/pass_list.hpp>
#include <rendering_engine/passes/resource_store.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/post_settings.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_services.hpp>
#include <rendering_engine/render_stats.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui_draws.hpp>
#include <rendering_engine/view.hpp>
#include <rendering_engine/view_resources.hpp>

namespace rendering_engine
{
    struct texture_asset;
    struct display_output_pass;
    struct environment_probe;
    struct material_template;
    struct basic_material;
    struct instanced_material;
    struct phong_material;
    struct standard_material;
    struct point_cloud_material;
    struct line_material;
    struct grid_material;
    struct ui_material;
    struct temporal_upscaler;
    struct frame_generator;
    class baked_lighting;
    class light_function_atlas;
    class light_profile_atlas;
    class global_distance_field_volume;
    struct surface_cache;
    class ray_tracing_scene;
    class reflection_probe_atlas;
    class render_texture;
    class ui_draw_recorder;
    struct particle_system;
    struct volume_grid_buffer;
    class fluid_simulator;
    class hair_renderer;
    class hair_simulator;

    namespace debug_draw
    {
        struct infinite_grid;
        struct line_batches;
    } // namespace debug_draw

    namespace gpu
    {
        struct command_encoder;
        struct overlay_renderer;
    } // namespace gpu

#if defined(ALPHAENGINE_TOOLS)
    namespace gpu
    {
        struct shader_hot_reload;
    }
#endif

    /**
     * @brief Orchestrates the rendering subsystem: the off-screen targets,
     *        the ordered pass list, the post settings and stats, and the
     *        frame itself.
     *
     * Owned by @ref runtime::engine. It owns two parts it hands out:
     *
     * - a @ref render_world — what is drawn: the mesh, UI, light and
     *   camera proxies (and the camera arbitration), the environment probe
     *   and the fog (@ref world);
     * - a @ref material_library — the built-in material templates and
     *   instances (@ref materials).
     *
     * The material and environment calls below forward to those two, so
     * game code keeps reaching them through the renderer. The owner hands @ref init every subsystem and setting
     * the renderer reads (see @ref render_services), brings the window and
     * the GPU device up before @ref init and takes them down after
     * @ref quit. @ref init constructs the built-in passes (which own their
     * per-frame bind-group layouts), then the material library (which
     * reads those layouts when building its pipelines), and registers the
     * passes through @ref add_pass — the same call engine, game or tool
     * code uses to add a pass of its own, next to @ref remove_pass and
     * @ref set_pass_enabled; the renderer keeps no pointer to any pass.
     * @ref quit tears them down in reverse order, and the members are
     * declared so that their destruction follows the same order. All
     * methods must be called from the main thread.
     */
    struct ALPHA_API renderer
    {
        renderer();
        // Defined out-of-line in renderer.cpp so the std::unique_ptr
        // members' destructors are only instantiated where their types
        // are complete. The header keeps them forward-declared.
        ~renderer();

        /**
         * @brief Initializes the built-in passes / materials against the live gpu device @p services
         *        names, sized to its drawable, and keeps @p services for the frames that follow (see
         *        @ref render_services for what each member is read for). Must be called once before
         *        @ref render.
         */
        void init(const render_services& services);

        /** @brief Tears the materials and passes down, ahead of the gpu device and the window. */
        void quit();

        /**
         * @brief Renders one frame: each of the frame's views (see
         *        @ref collect_views) through the shadow, scene and post
         *        stages, then the UI and overlay stages once.
         *
         * Validates the pass list first when a pass was added or removed since
         * the last frame. Then, for each view, walks the enabled passes of the
         * per-view stages twice — every pass's @ref pass::prepare, then every
         * pass's @ref pass::record — giving each pass the same
         * @ref frame_context for the view (active camera, lights,
         * draw lists, viewport, frame index, this frame's and the previous
         * frame's temporal-AA jitter, the previous frame's unjittered
         * view-projection, the settings, and the frame's @ref resource_store,
         * cleared and seeded with the swapchain and the off-screen targets
         * before any pass prepares) so they cannot disagree mid-frame. The
         * active camera is the world's arbitration result
         * (@ref render_world::active_camera: the highest-priority enabled
         * camera proxy) evaluated once here, so a camera destroyed or disabled
         * since the last frame is replaced by the runner-up without any owner
         * bookkeeping, and the enabled light proxies are gathered once here in
         * packing order. The mesh and UI proxies become the frame's draw lists
         * once here too (@ref mesh_draw_builder, @ref ui_draw_builder, which
         * also upload the instance snapshots, joint palettes and UI quads the
         * proxies carry), before any pass prepares. Everything a pass reads
         * about the world is a proxy its owner wrote before the frame; the
         * world refuses to create or destroy a proxy until the frame ends
         * (@ref render_world::begin_frame). The renderer is the only place that
         * advances the frame index, the jitter sequence and the previous-frame
         * matrix, and it drops the latter across a no-camera frame or a change
         * of arbitrated camera. Every draw a pass records comes from those
         * lists (plus, for the debug pass, the ImGui draw data built before the
         * walk); no event is broadcast while a pass is recording, so debug /
         * gizmo callers create an overlay mesh proxy rather than subscribe. The
         * walk is bracketed by @c gpu::device::begin_frame / @c end_frame: the
         * device waits for the previous frame before any pass writes its
         * per-frame buffers and presents inside @c end_frame.
         */
        void render();

        /**
         * @brief Follows a change of the drawable's pixel size.
         *
         * Called by the @ref core::window_resized listener @ref init
         * installs, right after it forwarded the size to
         * @c gpu::device::resize_swapchain. The listener runs from the
         * window's event pump inside @c engine::tick, before the frame is
         * built, so no command encoder is recording; the method asserts
         * as much and must not be called from inside @ref render.
         *
         * A zero dimension (a minimised window; the main loop skips frames
         * until it is restored) and a size equal to the current one are
         * ignored. Otherwise it records the new size, which the views on the
         * swapchain follow: each one's HDR scene-colour target (and its
         * depth), LDR target and transients are made anew at the top of the
         * next frame — new targets first, so every handle the passes compare
         * against changes, and the old ones are released a frame later
         * (@ref view_resources::release_retired) — while a view of a
         * fixed-size render target keeps its size. It calls
         * @ref pass::resize on every pass in order (the UI pass rebuilds its
         * pixel-space projection; the passes that work per view follow each
         * view's size from its store), drops what the views' last frames
         * published (it names targets about to be released), and reports
         * the new aspect to the world
         * (@ref render_world::set_drawable_aspect), whose camera owners hand
         * it to their cameras (@ref camera::set_aspect_ratio) before the
         * next frame, so the projection matches the new drawable. The
         * temporal-AA jitter is derived from each view's size on every
         * @ref render, so it needs no notification. Shadow maps are
         * fixed-size by design and unaffected.
         *
         * Releasing the old targets is safe: the device defers the free
         * until the last command buffer that referenced them has retired.
         */
        void on_resize(uint32_t pixel_width, uint32_t pixel_height);

        /**
         * @brief The GPU device @ref init was handed, which the passes, the
         *        materials, the render targets and the debug grid and line
         *        batches are built on. Valid between @ref init and
         *        @ref quit.
         */
        gpu::device& device() const;

        /** @brief What the renderer draws; see @ref render_world. */
        render_world& world() noexcept
        {
            return m_world;
        }

        /** @copydoc world() */
        const render_world& world() const noexcept
        {
            return m_world;
        }

        /**
         * @brief The capture reflection probe @p probe holds, read back from
         *        the GPU, for a tool to bake (@c assets::encode_reflection_capture);
         *        none before the probe is captured, or on a device without
         *        the probes. Waits for the GPU, so it is no frame-loop call.
         */
        std::optional<assets::reflection_capture>
        read_reflection_probe_capture(reflection_probe_proxy_handle probe) const;

        /** @brief The ordered pass list, to look at (@ref add_pass and its kin change it). */
        const pass_list& passes() const noexcept
        {
            return m_passes;
        }

        /**
         * @brief The built-in materials, built in @ref init; see
         *        @ref material_library.
         */
        material_library& materials() noexcept
        {
            return m_materials;
        }

        /**
         * @brief Sets the overlay the debug pass records after the debug
         *        geometry every frame (@ref frame_context::overlay), or null
         *        to stop. Non-owning: the caller clears it before the
         *        overlay renderer goes. Nothing draws it without a debug
         *        pass (release builds).
         */
        void set_overlay(gpu::overlay_renderer* overlay);

        /**
         * @brief Adds @p p to the pass list at @p placement: at the end of
         *        a @ref render_stage, or right before or after a pass
         *        already in the list, named as its @ref pass::name returns
         *        it (@ref builtin_passes names the built-in ones).
         *
         * The built-in passes are registered through this call in
         * @ref init; engine, game or tool code adds its own the same way,
         * at any time between @ref init and @ref quit outside a frame. The
         * renderer owns the pass from here on and destroys it in
         * @ref remove_pass or @ref quit, before the GPU device; a pass that
         * owns GPU resources builds them on @ref device. The pass joins
         * the next frame: the list is validated (see
         * @ref pass_list::validate) and the GPU profiler resized before it
         * records. Returns the pass, or null when it is refused (logged):
         * a pass of the same name is in the list, or the placement's
         * anchor is not.
         */
        pass* add_pass(std::unique_ptr<pass> p, const pass_placement& placement);

        /**
         * @brief Removes and destroys the pass named @p name — a built-in
         *        one as much as any other; false when there is none. Not
         *        during a frame. The GPU resources the pass owned are
         *        released once the frames using them have retired.
         */
        bool remove_pass(std::string_view name);

        /**
         * @brief Puts @p upscaler in the temporal upscaler's place of the
         *        pass list (@ref builtin_passes::taa, right after the
         *        volumetric fog), replacing the one there, or, for null,
         *        restores the built-in temporal AA.
         *
         * An external upscaler (FSR, DLSS, XeSS) derives from
         * @ref temporal_upscaler, which hands it the jittered scene colour,
         * depth and motion vectors at the render resolution, the jitter and
         * the exposure, and takes the scene colour it writes at the output
         * resolution. Whether it runs stays @c post_settings::taa.enabled.
         * Between frames only. False when the drawable is degenerate (there
         * is no upscaler's place to fill) or the pass could not be placed.
         */
        bool set_temporal_upscaler(std::unique_ptr<temporal_upscaler> upscaler);

        /**
         * @brief Puts @p generator in the frame generator's place of the
         *        pass list (@ref builtin_passes::frame_generation, in
         *        @ref render_stage::generation), replacing the one there, or,
         *        for null, removes it, and decides again whether frames are
         *        generated (@ref frame_generation_active). Between frames only.
         */
        void set_frame_generator(std::unique_ptr<frame_generator> generator);

        /**
         * @brief Whether each frame presents a generated image before its
         *        rendered one: @c graphics_settings::frame_generation, with a
         *        generator the device can run (@ref select_frame_generation).
         */
        bool frame_generation_active() const noexcept
        {
            return m_frame_generation;
        }

        /** @brief The frames rendered, and the images presented, since init. */
        uint64_t rendered_frames() const noexcept
        {
            return m_rendered_frames;
        }
        uint64_t presented_frames() const noexcept
        {
            return m_presented_frames;
        }

        /** @brief The images the last frame presented: 2 when it presented a generated one first, else 1. */
        uint32_t last_frame_presents() const noexcept
        {
            return m_last_frame_presents;
        }

        /**
         * @brief The image the last frame generated and presented before its own, an @c rgba16_float texture at
         *        the composition's size: the generator's output (@ref frame_resources::generated_frame), after the
         *        post chain and with the UI and overlay stages drawn over it, before the display encoding; invalid
         *        when the frame presented none.
         */
        gpu::texture generated_frame_texture() const noexcept
        {
            return m_generated_frame;
        }

        /**
         * @brief Enables or disables the pass named @p name from the next
         *        frame; false when there is none. A disabled pass keeps its
         *        place and follows resizes, but neither prepares nor
         *        records, so it publishes nothing and the passes after it
         *        fall back as they would without it. Not during a frame.
         */
        bool set_pass_enabled(std::string_view name, bool enabled);

        /** @brief Whether a pass named @p name is in the list and enabled. */
        bool pass_enabled(std::string_view name) const;

        /** @brief @ref material_library::get_basic_material. Valid between @ref init and @ref quit. */
        basic_material& get_basic_material();

        /** @brief @ref material_library::get_instanced_material. Valid between @ref init and @ref quit. */
        instanced_material& get_instanced_material();

        /** @brief @ref material_library::get_phong_material. Valid between @ref init and @ref quit. */
        phong_material& get_phong_material();

        /** @brief @ref material_library::get_standard_material. Valid between @ref init and @ref quit. */
        standard_material& get_standard_material();

        /**
         * @brief @ref material_library::create_standard_material with the
         *        world's current environment probe (see @ref set_environment),
         *        so the new material picks up image-based ambient
         *        immediately. The returned material must not outlive the
         *        renderer.
         */
        std::unique_ptr<standard_material> create_standard_material();

        /** @brief @ref material_library::get_standard_material_template. */
        const std::shared_ptr<material_template>& get_standard_material_template() const;

        /** @brief @ref material_library::get_point_cloud_material. Valid between @ref init and @ref quit. */
        point_cloud_material& get_point_cloud_material();

        /** @brief @ref material_library::get_line_material. Valid between @ref init and @ref quit. */
        line_material& get_line_material();

        /** @brief @ref material_library::get_debug_line_material. Valid between @ref init and @ref quit. */
        line_material& get_debug_line_material();

        /** @brief @ref material_library::get_grid_material. Valid between @ref init and @ref quit. */
        grid_material& get_grid_material();

        /**
         * @brief @ref material_library::create_grid_material. Valid between
         *        @ref init and @ref quit; the returned material must not
         *        outlive the renderer.
         */
        std::unique_ptr<grid_material> create_grid_material(float fade_distance);

        /** @brief @ref material_library::get_ui_material. Valid between @ref init and @ref quit. */
        ui_material& get_ui_material();

        /** @brief @ref material_library::get_ui_text_material. Valid between @ref init and @ref quit. */
        ui_material& get_ui_text_material();

        /**
         * @brief The editor's ground grid, created in @ref init for Debug
         *        builds and shown or hidden from the editor's Helpers panel;
         *        null in other builds and outside @ref init / @ref quit.
         */
        debug_draw::infinite_grid* editor_grid() noexcept;

        /**
         * @brief Sets the runtime-tunable post-processing chain parameters.
         *
         * Stored and copied into @ref frame_context::post every
         * @ref render so each post pass can read the fields it owns
         * (rewriting its own UBO only when a value actually changed; the
         * tonemap pass takes @c exposure and @c tonemap_op from here too).
         * @c taa.enabled switches temporal AA at runtime: it enables or
         * disables the TAA pass, and the projection jitter and the velocity
         * pass's work follow from the next frame; FXAA, the alternative,
         * applies while it is off. @ref init starts it from
         * @c rendering_engine::graphics_settings::temporal_aa. A degenerate
         * drawable registers no TAA pass, so the stored value is what really
         * runs, which @ref get_post_settings reports. A new @c grading.lut path is loaded through
         * the asset cache at the top of the next @ref render (the cache is
         * only up once the engine has finished initialising). See
         * @ref post_settings for why scene-wide fog (@ref set_fog) is not
         * part of this struct. @ref init calls this with the values
         * @c rendering_engine::post_process_settings resolved at startup.
         */
        void set_post_settings(const post_settings& settings);

        /** @brief The runtime-tunable post-processing chain parameters currently in effect. */
        const post_settings& get_post_settings() const;

        /**
         * @brief Whether the colour-grading LUT @c post_settings::grading.lut
         *        names is loaded and usable. False while the path is empty,
         *        before the next @ref render resolves a new path, and when
         *        the image failed to load or is not an N^2 x N strip (the
         *        failure is logged once per path).
         */
        bool grading_lut_loaded() const;

        /**
         * @brief Turns the depth pre-pass on or off.
         *
         * Stored and copied into @ref frame_context::depth_prepass every
         * @ref render, so the change applies from the next frame: the
         * @ref depth_prepass lays the opaque queue's depth down ahead of
         * the scene pass, which then loads it and shades each pre-passed
         * surface once (see @ref depth_prepass). Seeded in @ref init from
         * @c rendering_engine::graphics_settings::depth_prepass (off by default). The
         * pass itself is always registered, so this never rebuilds the
         * list. A view whose ambient occlusion is active
         * (@c post_settings::ambient_occlusion) runs the pre-pass while this
         * is off as well.
         */
        void set_depth_prepass(bool enabled);

        /** @brief Whether the depth pre-pass is enabled (see @ref set_depth_prepass). */
        bool depth_prepass_enabled() const;

        /**
         * @brief What the device runs of the renderer's paths and what takes its fallback, decided at @ref init
         *        (render_feature_plan.hpp).
         */
        const render_feature_plan& feature_plan() const noexcept
        {
            return m_feature_plan;
        }

        /**
         * @brief Whether the sun's shadow is ray traced: @c graphics_settings::ray_traced_shadows was on at
         *        @ref init and the device has ray queries (see @ref ray_traced_shadow_pass).
         */
        bool ray_traced_shadows_active() const noexcept;

        /**
         * @brief Whether the reflections are ray traced: @c graphics_settings::ray_traced_reflections was on at
         *        init and the device has ray queries.
         */
        bool ray_traced_reflections_active() const noexcept;

        /**
         * @brief The global distance field, while @c graphics_settings::distance_fields was on at init and the
         *        device composes it; null otherwise.
         */
        const global_distance_field_volume* global_distance_field() const noexcept;

        /**
         * @brief The surface cache, while @c graphics_settings::global_illumination was @c dynamic at init and the
         *        device keeps it; null otherwise.
         */
        const rendering_engine::surface_cache* surface_cache() const noexcept;

        /**
         * @brief Whether the dynamic irradiance volumes update their probes: @c graphics_settings::dynamic_gi was
         *        on at @ref init and the device has ray queries (see @ref dynamic_irradiance_pass).
         */
        bool dynamic_gi_active() const noexcept;

        /**
         * @brief This frame's scene / draw statistics (mesh proxy count,
         *        draw calls, instances, triangles, vertices).
         *
         * Refreshed by the scene pass every @ref render; the debug overlay
         * reads it. Reflects the most recently completed scene pass.
         */
        const render_stats& get_render_stats() const;

        /**
         * @brief This frame's GPU particle statistics: the world's particle
         *        effects, those simulated, their emitters, the budget and
         *        what of it they hold, and the live particles, read back a
         *        few frames late (see @c particles/particle_system.hpp).
         */
        const particle_stats& get_particle_stats() const;

        /**
         * @brief The per-pass GPU timer: last frame's GPU time of every
         *        pass, from the device's timestamp queries.
         *
         * Disabled (empty timings, @c enabled() false) on a device
         * without timestamp support. The debug overlay's profiler panel
         * reads it.
         */
        const gpu_profiler& get_gpu_profiler() const;

        /**
         * @brief Whether @ref render is recording a frame now: work of its
         *        own a caller submits to the device (a lighting bake's
         *        step, say) runs only while it is not.
         */
        bool in_frame() const noexcept
        {
            return m_in_frame;
        }

        /**
         * @brief Pixel width and height of the output (the LDR target,
         *        @ref ldr_color_texture), the drawable size the targets were
         *        last built for; 0 before @ref init.
         */
        uint32_t target_width() const;
        uint32_t target_height() const;

        /**
         * @brief Pixel width and height of @ref ldr_color_texture: the
         *        primary view's output (the main view's is the drawable's,
         *        @ref target_width); 0 before its first frame.
         */
        uint32_t ldr_color_width() const;
        uint32_t ldr_color_height() const;

        /**
         * @brief Pixel width and height the scene renders at (the HDR scene
         *        colour and its depth): the output size times the render
         *        scale (@c effective_render_scale of the graphics settings),
         *        at least a pixel; 0 before @ref init.
         */
        uint32_t render_width() const;
        uint32_t render_height() const;

        /** @brief Names of every pass in the list, in recording order, enabled or not (see @ref pass_enabled). */
        std::vector<std::string> pass_names() const;

        /**
         * @brief The compiled frame graph of the pass list, index for index
         *        with @ref pass_names: which passes run, the transitions
         *        they enter with and the transients with their lifetimes.
         */
        const compiled_graph& frame_graph() const noexcept;

        /// The primary view's transient textures as allocated now, with where each lives.
        const transient_pool& transients() const noexcept;

        /**
         * @brief A readable dump of the compiled frame graph with the
         *        transients' placement (see @ref format_frame_graph).
         *        Builds with the tools (Debug, Development) log it at debug
         *        level whenever the graph or its transients change.
         */
        std::string frame_graph_dump() const;

        /**
         * @brief The primary view's off-screen HDR scene-colour texture the
         *        scene pass renders into: post lighting, skybox, volumetric fog and bloom,
         *        pre-tonemap (while motion blur runs, bloom lands in the
         *        pass's blurred copy instead).
         *
         * Read-only accessor for tooling (the debug overlay's render-target
         * viewer); invalid before the primary view's first frame.
         */
        gpu::texture scene_color_texture() const;

        /**
         * @brief Depth attachment of the primary view's HDR scene-colour
         *        target; see @ref frame_resources::scene_depth for the
         *        encoding. Invalid before the primary view's first frame.
         */
        gpu::texture scene_depth_texture() const;

        /**
         * @brief The primary view's tonemapped LDR colour texture the post
         *        chain resolves into. Invalid before the primary view's first
         *        frame.
         */
        gpu::texture ldr_color_texture() const;

        /**
         * @brief The format of @ref ldr_color_texture: rgba8, or rgba16f while
         *        the primary view draws into the composition of HDR output,
         *        where it holds highlights over SDR white (1).
         */
        gpu::texture_format ldr_color_format() const;

        /**
         * @brief The composition target of HDR output (@ref
         *        frame_resources::composition, @ref composition_format), the
         *        frame as composed before the display output pass encodes it;
         *        invalid while HDR output is off.
         */
        gpu::texture composition_texture() const;

        /** @brief The pixel width and height of @ref composition_texture; 0 while HDR output is off. */
        uint32_t composition_width() const;
        uint32_t composition_height() const;

        /**
         * @brief Per-pixel motion vectors the velocity pass published for
         *        the primary view's last frame (@ref frame_resources::velocity), or an
         *        invalid handle when it published none. Only rewritten
         *        while temporal AA or motion blur consumes it.
         */
        gpu::texture velocity_texture() const;

        /**
         * @brief Directional-light cascaded shadow map the shadow pass
         *        published for the primary view's last frame: a depth 2D-array texture,
         *        one layer per cascade, holding cleared, unused depth while
         *        no shadow-casting directional light is present (see
         *        @ref directional_shadow_data). Invalid before the first
         *        frame, after a resize or a change to the pass list until
         *        the next frame, and without a shadow pass.
         */
        gpu::texture directional_shadow_map() const;

        /**
         * @brief The local-light shadow atlas the local shadow pass
         *        published for the last frame; see @ref directional_shadow_map.
         */
        gpu::texture shadow_atlas() const;

        /** @brief @ref render_world::environment_brdf_lut on @ref world. */
        gpu::texture environment_brdf_lut() const;

        /**
         * @brief Sets (or clears) the scene's image-based-lighting
         *        environment plus background.
         *
         * Stores @p env in the @ref world, whose cube map the skybox pass
         * draws as the background from the next frame, and attaches the same
         * environment to every live @ref standard_material instance — the
         * built-in one and each one made by @ref create_standard_material,
         * whenever it was created — so their surfaces pick up image-based
         * ambient (@ref material_library::set_environment). Pass
         * @c nullptr to drop the skybox and revert the materials to flat
         * ambient. The @ref environment_probe is non-owning and must
         * outlive the scene (or be cleared first).
         */
        void set_environment(const environment_probe* env);

        /**
         * @brief Sets the scene-wide atmospheric fog in the @ref world.
         *
         * Copied into the frame context each frame and into the per-view
         * @ref view_globals block by the scene pass, so the built-in lit
         * materials (@ref phong_material, @ref standard_material) blend
         * toward the fog colour by camera distance. Pass a
         * @ref fog_settings with @ref fog_mode::none (the default) to
         * disable fog.
         */
        void set_fog(const fog_settings& fog);

        /**
         * @brief Sets the scene's atmosphere (see @ref atmosphere_settings).
         *
         * While it is enabled the renderer builds its model (again whenever
         * the settings change, the tables spread over the job pool), draws
         * the sky through it in place of the environment's cube map (the
         * atmosphere pass and the skybox), sees every view's surfaces,
         * particles and clouds through its air (the aerial perspective pass,
         * unless @ref atmosphere_settings::aerial_perspective is off),
         * colours every view's directional lights by the transmittance
         * toward them from the view's camera, and lights the scene's ambient
         * and reflections from an environment it builds from the same sky, at
         * the ground, whenever the sun (the first enabled directional light)
         * has moved by @ref atmosphere_settings::environment_update_angle or
         * changed its illuminance, in place of the environment
         * @ref set_environment sets, which it hands back once the
         * atmosphere is disabled. Each takes effect from the next frame.
         */
        void set_atmosphere(const atmosphere_settings& atmosphere);

        /**
         * @brief Sets the scene's cloud layer (see @ref cloud_settings),
         *        which the volumetric clouds pass marches and blends over the
         *        sky from the next frame, lit by the atmosphere's sun and sky
         *        while one is drawn and by the view's first directional light
         *        and its ambient otherwise.
         */
        void set_clouds(const cloud_settings& clouds);

        /** @brief The scene's cloud layer, as last set. */
        const cloud_settings& clouds() const noexcept
        {
            return m_world.clouds();
        }

        /** @brief The scene's atmosphere, as last set. */
        const atmosphere_settings& atmosphere() const noexcept
        {
            return m_world.atmosphere();
        }

        /**
         * @brief The environment the atmosphere built and lights the scene
         *        with, or null while none is drawn.
         */
        const environment_probe* atmosphere_environment() const noexcept
        {
            return m_atmosphere_environment.get();
        }

    private:
        // The members are declared in dependency order: each is destroyed
        // (and @ref quit releases it) before the ones declared above it.
        // Everything that keeps proxies in the world goes before it, the
        // passes (which read it, and whose per-frame layouts the materials
        // were built against) go before the materials, and the materials
        // before the targets. @ref quit walks
        // the same order explicitly, since the GPU device the resources are
        // freed through goes down right after it, before this object is
        // destroyed.

        // The subsystems and settings handed to @ref init, read by the
        // frames that follow; cleared at the end of @ref quit.
        render_services m_services{};

        // What the device runs of the renderer's paths and what falls back,
        // decided in @ref init (see @ref feature_plan).
        render_feature_plan m_feature_plan{};

        // What is drawn (see @ref world). Owns no GPU resource; declared
        // first so every pass and debug batch below that points into it is
        // gone before it.
        render_world m_world;

        // Where the wind has carried the cloud layer, moved on every frame.
        cloud_drift m_cloud_drift;

        // The built-in materials (see @ref materials), built in @ref init
        // after the passes, against the per-frame layouts they own, and
        // released after them.
        material_library m_materials;

        // The local reflection probes' atlas and capture (see
        // reflection_probe_atlas.hpp), built in @ref init and released in
        // @ref quit with the passes that bind its textures.
        std::unique_ptr<reflection_probe_atlas> m_reflection_probes;

        // The lightmaps and lightmap UVs the frame's meshes are drawn with
        // (lighting/baked_lighting.hpp), updated before the draws are built.
        std::unique_ptr<baked_lighting> m_baked_lighting;

        // The IES profiles the frame's enabled lights name, a layer each
        // (lighting/light_profiles.hpp), given their layers once the lights
        // are gathered.
        std::unique_ptr<light_profile_atlas> m_light_profiles;

        // The light functions the frame's enabled lights name, a layer each
        // (lighting/light_functions.hpp), drawn before any view records.
        std::unique_ptr<light_function_atlas> m_light_functions;

        // The buffer of the drawn volumes' grids (volumes/volume_grids.hpp),
        // gathered and uploaded once per frame, which the volumetric fog
        // pass marches; created at init, released in quit.
        std::unique_ptr<volume_grid_buffer> m_volumes;

        // The grid fluids (volumes/fluid_simulator.hpp), stepped on the
        // frame's encoder before any view records; created at init,
        // released in quit.
        std::unique_ptr<fluid_simulator> m_fluids;
        // The strand hair (hair/hair_simulator.hpp), stepped on the frame's
        // encoder before any view records.
        std::unique_ptr<hair_simulator> m_hair;
        // The strand hair's drawing (hair/hair_renderer.hpp): the hair
        // passes draw through it; created at init, released in quit.
        std::unique_ptr<hair_renderer> m_hair_renderer;

        // The scene's acceleration structures (lighting/ray_tracing_scene.hpp),
        // built at the head of every frame while ray-traced shadows run or
        // a dynamic irradiance volume is updated; null while neither can.
        std::unique_ptr<ray_tracing_scene> m_ray_tracing;
        // The global distance field (graphics_settings::distance_fields).
        std::unique_ptr<global_distance_field_volume> m_global_distance_field;
        // The surface cache (graphics_settings::global_illumination dynamic).
        std::unique_ptr<rendering_engine::surface_cache> m_surface_cache;

        // Whether the frame has a dynamic irradiance volume to update.
        bool dynamic_irradiance_runs() const noexcept;

        // The atmosphere's model, built for m_atmosphere_settings (the
        // settings as handed in; the model holds them as it sanitised
        // them), and its revision, which moves with every model; null while
        // the world's atmosphere is disabled (see @ref set_atmosphere).
        std::unique_ptr<atmosphere_model> m_atmosphere;
        uint64_t m_atmosphere_revision{0};

        // The environment built from the atmosphere's sky, the sun and the
        // model revision it was built for; released in @ref quit after the
        // materials that bind it.
        std::unique_ptr<environment_probe> m_atmosphere_environment;
        uint64_t m_atmosphere_environment_revision{0};
        atmosphere_sun m_atmosphere_environment_sun{};
        // Beside the sun, which fills the padding either leaves alone.
        atmosphere_settings m_atmosphere_settings{};

        // The environment set_environment last set, which the world and
        // the materials take while no atmosphere environment stands in.
        const environment_probe* m_user_environment{nullptr};

        // The GPU particles (particles/particle_system.hpp): the buffer
        // every playing effect's particles live in and the pipelines that
        // simulate and draw them, built in @ref init, updated from the
        // world's particle proxies before any view records, and released
        // in @ref quit after the passes that record through it.
        std::unique_ptr<particle_system> m_particles;

        // The colour-grading LUT loaded for @ref m_grading_lut_path (null
        // when that is empty, failed to load or is not a strip LUT), and
        // the path it was resolved for. @ref update_grading_lut reloads
        // when @c m_post_settings.grading.lut differs from the path. The
        // handle keeps the cached texture alive; released in @ref quit
        // before the device.
        std::shared_ptr<texture_asset> m_grading_lut;
        std::string m_grading_lut_path;

        // This frame's draw statistics, filled by the scene pass (which
        // holds a pointer to it, so it is declared ahead of the passes) and
        // surfaced via @ref get_render_stats.
        render_stats m_render_stats{};

        // Ordered pass list recorded once per frame in @ref render.
        // Populated through @ref add_pass: by @ref init with the built-in
        // passes, and by whatever code adds its own later. Validated
        // whenever it changed, and torn down in @ref quit before the
        // materials and the GPU device the passes reference.
        pass_list m_passes;

        // The resource sets of the views rendered lately, one per view key
        // (see @ref view_resources): each view's targets, resource store,
        // transients, temporal history, lights and what every pass keeps
        // for it. A set is made the first frame its view renders and
        // destroyed the first frame the view is missing from the list. The
        // stores are kept until the next frame, so the tooling accessors
        // (@ref velocity_texture and the others) read the primary view's last
        // values. @ref quit releases them before the passes.
        std::vector<std::unique_ptr<view_resources>> m_views;

        // The resource sets of the views that left the list last frame,
        // released at the top of the next (see @ref update_views).
        std::vector<std::unique_ptr<view_resources>> m_retired_views;

        // This frame's views, in the order they render (see
        // @ref collect_views).
        std::vector<view> m_frame_views;

        // What @ref transients returns while there is no primary view.
        transient_pool m_no_transients;

        // The key of the last frame's primary view: the main view, or
        // without one the first view on the swapchain. The tooling
        // accessors (@ref scene_color_texture and the others) and the GPU
        // profiler follow it, and the scene pass fills the draw statistics
        // from it.
        view_key m_primary_view{};

        // Set by @ref add_pass and @ref remove_pass; @ref render validates
        // the list and resizes the GPU profiler before the next frame.
        bool m_pass_list_changed{false};

        // The overlay the debug pass records (see @ref set_overlay),
        // handed to it as @ref frame_context::overlay. Non-owning.
        gpu::overlay_renderer* m_overlay{nullptr};

        // Per-pass GPU timer over the pass list, brought up after the list
        // is validated in @ref init and released before the device in
        // @ref quit. Surfaced via @ref get_gpu_profiler.
        gpu_profiler m_gpu_profiler;

#if defined(ALPHAENGINE_TOOLS)
        // Tools builds: the editor's ground grid, and the batches that draw
        // the world's debug-draw list, created in @ref init. They draw
        // through mesh proxies over the material library's grid and line
        // materials, so they go (in @ref quit, and by declaration order)
        // before both.
        std::unique_ptr<debug_draw::infinite_grid> m_editor_grid;
        std::unique_ptr<debug_draw::line_batches> m_debug_lines;

        // Tools-build shader hot reload over the shader library's
        // override root (see gpu/shader_hot_reload.hpp). Installed in
        // @ref init right after the device, before any pass or template
        // creates a module, so every library module registers with it;
        // polled at the top of @ref render, between frames; released at
        // the start of @ref quit. Null when overrides are off.
        std::unique_ptr<gpu::shader_hot_reload> m_shader_hot_reload;
#endif

        // The window_resized listener that keeps the swapchain extent and,
        // through @ref on_resize, the off-screen targets and passes in
        // step with the drawable. Held from @ref init to @ref quit so it
        // is dropped before the device it resizes is torn down.
        core::subscription m_window_resized_subscription;

        // Runtime-tunable post-processing chain parameters, set via
        // @ref set_post_settings and copied into
        // @ref frame_context::post each @ref render so the post passes
        // can read the fields they own. Seeded by @ref init from
        // @c rendering_engine::post_process_settings, whose defaults match each pass's
        // compiled-in values.
        post_settings m_post_settings{};

        // Whether the depth pre-pass runs, set via @ref set_depth_prepass
        // (seeded from the graphics settings in @ref init) and copied into
        // @ref frame_context::depth_prepass each @ref render.
        bool m_depth_prepass_enabled{false};

        // Whether @ref render submits the frame as two command buffers
        // (graphics_settings::split_submit), read in @ref init.
        bool m_split_submit{false};

        // Whether the sun's shadow is ray traced and the dynamic irradiance
        // volumes are updated (see the accessors).
        bool m_ray_traced_shadows{false};
        bool m_ray_traced_reflections{false};
        // Whether the distance field lighting pass runs
        // (graphics_settings::distance_field_ao, distance_field_shadows).
        bool m_distance_field_lighting{false};

        // Whether the depth pre-pass draws the surface target on every view
        // (graphics_settings::surface_target).
        bool m_surface_target{false};
        bool m_dynamic_gi{false};
        // Whether the screen probes trace the surface cache: dynamic global
        // illumination on a device with ray queries.
        bool m_screen_probes{false};
        // Whether they trace the global distance field instead: dynamic
        // global illumination without ray queries, or with
        // graphics_settings::screen_probes_distance_field.
        bool m_screen_probe_field{false};
        // The path tracer's rays walk the hardware ray-tracing scene, which
        // is then built every frame with its surfaces.
        bool m_path_tracer_hardware{false};

        // The drawable's pixel size, which views on the swapchain follow
        // (and, through pass::resize, every pass). @ref on_resize compares
        // against it so a resize event that repeats the live size is a
        // no-op.
        uint32_t m_target_width{0};
        uint32_t m_target_height{0};

        // In HDR output (graphics.hdr_output not off), the rgba16f target at
        // the drawable's size the views on the swapchain, the UI and the
        // tool overlays draw into, and which the display output pass
        // encodes into the swapchain (frame_resources::composition); empty
        // otherwise. See update_display_output.
        color_target m_composition{};
        uint32_t m_composition_width{0};
        uint32_t m_composition_height{0};
        // The headroom the views on the swapchain tonemap into
        // (view_output::hdr_headroom): above 1 while the device presents in
        // an HDR encoding, 1 otherwise. See update_display_output.
        float m_hdr_headroom{1.0f};
        // The peak, in nits, the HDR10 metadata was last handed to the
        // device with; 0 before the first.
        float m_hdr_metadata_peak{0.0f};
        // The encoding and the headroom the log last reported in HDR output;
        // a headroom of 0 reports the next frame's.
        float m_logged_headroom{0.0f};
        gpu::display_encoding m_logged_encoding{gpu::display_encoding::sdr};
        // The display output pass once HDR output has been on (it joins the
        // list then), owned by the list.
        display_output_pass* m_display_output{nullptr};
        // Whether HDR output was on for the last frame.
        bool m_hdr_output{false};
        // Whether the frame composes into the composition target: in HDR output, for a UI backdrop, or for
        // frame generation.
        bool m_composed{false};

        // Frame generation: whether the settings ask for it, whether it runs
        // (set_frame_generator), whether a generator was set since init, the
        // last reason it does not run that was warned of (cleared when one
        // runs), the views' problems warned of since generation last ran (a
        // bit per frame_generation_views), and the frames rendered and
        // presented.
        bool m_frame_generation_asked{false};
        bool m_frame_generation{false};
        bool m_frame_generator_offered{false};
        uint8_t m_warned_generation_views{0};
        std::string m_frame_generation_warning;
        // Why FSR 3, the generator init sets by default, cannot run on the device, which set_frame_generator
        // warns of when it is handed no generator while none was ever set; empty when it runs, another generator
        // was asked for or one was set since.
        std::string m_default_generator_problem;
        uint64_t m_rendered_frames{0};
        uint64_t m_presented_frames{0};
        uint32_t m_last_frame_presents{0};
        gpu::texture m_generated_frame{};

        // The render scale fixed at init and the primary view's scene size it
        // gives (@ref render_width).
        float m_render_scale{1.0f};
        uint32_t m_render_width{0};
        uint32_t m_render_height{0};

        // Set for the duration of @ref render so @ref on_resize can assert
        // it is not recreating targets while a frame is being recorded.
        bool m_in_frame{false};

        // Frames rendered so far; published as frame_context::frame_index
        // and drives the temporal-AA jitter sequence.
        uint64_t m_frame_index{0};

        // The enabled light proxies of the frame being rendered, in packing
        // order; refilled by every @ref render and published as
        // frame_context::lights.
        std::vector<const light_proxy*> m_frame_lights;

        // Each of @ref m_frame_lights' key (local_shadow_caster::key), at
        // the same index.
        std::vector<uint64_t> m_frame_light_keys;

        // The most local lights a view selects from @ref m_frame_lights
        // (into its view_resources::lights), read from the graphics
        // settings at init.
        uint32_t m_local_light_budget{1};

        // The decals: the atlas their maps are resampled into, the frame's
        // drawable decals and the selection of the view being rendered
        // (see @ref resolve_decals); created at init, released in
        // @ref quit.
        struct decal_state;
        std::unique_ptr<decal_state> m_decals;

        // Resolves every drawn decal of the world to its atlas layer for
        // the frame and draws the atlas layers that changed on @p encoder,
        // before any view records.
        void resolve_decals(gpu::command_encoder& encoder);

        // The frame's mesh draws, rebuilt by every @ref render from the
        // world's mesh proxies and published as frame_context::scene_draws
        // and overlay_draws, and the GPU resources those draws bind;
        // released in @ref quit before the materials.
        mesh_draw_builder m_mesh_draws;

        // The frame's UI draws, rebuilt by every @ref render from the
        // world's UI proxies and published as frame_context::ui_draws, and
        // the GPU resources those draws bind; released in @ref quit before
        // the materials.
        ui_draw_builder m_ui_draws;

        // Records each UI canvas's draws into its render texture, over the
        // ui pass's UiFrame layout; made at init, gone before the passes.
        std::unique_ptr<ui_draw_recorder> m_canvas_recorder;

        // What each UI canvas was last drawn as: its elements' signature, its
        // target and its background.
        struct drawn_canvas
        {
            ui_canvas_handle canvas{};
            uint64_t signature{0};
            const render_texture* target{nullptr};
            core::math::vec4 background{};
        };
        std::vector<drawn_canvas> m_canvases_drawn;

        // Draws every enabled UI canvas of the world that has a target into
        // it on @p encoder, before any view records, cleared to its
        // background, unless it is as it was when it was last drawn.
        void record_ui_canvases(gpu::command_encoder& encoder);

        // Fills @ref m_frame_views with this frame's views, in render
        // order (see rendering_engine::collect_views).
        void collect_views();

        // Destroys the resource sets of the views missing from
        // @ref m_frame_views, makes the ones that are new, and sizes every
        // view's targets and transients to its view; true when a transient
        // was allocated anew. Before the frame opens.
        bool update_views();

        // The resource set kept under @p key, or null.
        view_resources* find_view(const view_key& key) const;

        // The primary view's resource set (see @ref m_primary_view), or null
        // before its first frame.
        view_resources* primary_view() const;

        // Fills @p ctx for @p v, whose resource set is @p resources: its
        // camera, the lights it selects, its sizes, jitter and
        // reprojection, and its store, cleared and seeded with the
        // renderer's resources and the view's targets. @p clear_output says
        // whether the view is the first to write its output target this
        // frame.
        void begin_view(frame_context& ctx, const view& v, view_resources& resources, bool clear_output);

        // Records the passes from @p first to @p last of the list into
        // @p encoder for the view @p ctx describes, the ones the frame graph
        // schedules on the async compute queue first, each into an async
        // encoder submitted at once, and submits @p encoder where a joining
        // pass, or with split_submit the post stage, starts. @p hooks
        // bracket every pass (the GPU profiler), or null.
        void record_passes(std::unique_ptr<gpu::command_encoder>& encoder,
                           const frame_context& ctx,
                           pass_hooks* hooks,
                           size_t first,
                           size_t last);

        // Validates the pass list, logging the order, and sizes the GPU
        // profiler to it. Called by @ref init and, after a change, by
        // @ref render ahead of the frame.
        void rebuild_pass_list();

        // Whether temporal AA runs: the TAA pass is in the list and
        // enabled. Gates the projection jitter and post_settings::taa.
        bool temporal_aa_active() const;

        // Loads the colour-grading LUT @c m_post_settings.grading.lut
        // names through the asset cache (as linear data) when it differs
        // from the one last resolved, validating the strip shape. Called
        // by @ref render ahead of the frame; a path that fails is logged
        // and not retried until the path changes.
        void update_grading_lut();

        // Builds the atmosphere's model when the world's settings changed
        // and its environment when the sun moved, ahead of the frame (see
        // @ref set_atmosphere), and drops both once it is disabled.
        void update_atmosphere();

        // Hands the world and the materials the atmosphere's environment,
        // or the one set_environment set while there is none.
        void apply_environment();

        // Follows graphics.hdr_output and graphics.paper_white ahead of each
        // frame: asks the device for the encoding the mode gives on the
        // display it presents to, adds the display output pass the first
        // time HDR output is on and enables it only while it is, (re)creates the composition target at the
        // drawable's size then and releases it otherwise, and hands the
        // pass the paper white.
        void update_display_output();
        // Releases the composition target.
        void release_composition();
    };
} // namespace rendering_engine
