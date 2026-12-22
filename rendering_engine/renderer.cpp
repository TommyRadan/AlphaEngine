// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/renderer.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/time.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/debug_draw/debug_pass.hpp>
#include <rendering_engine/debug_draw/grid_pass.hpp>
#include <rendering_engine/debug_draw/infinite_grid.hpp>
#include <rendering_engine/debug_draw/line_batches.hpp>
#include <rendering_engine/decals/decal_atlas.hpp>
#include <rendering_engine/decals/decal_selection.hpp>
#include <rendering_engine/display_output.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/hair/hair_passes.hpp>
#include <rendering_engine/hair/hair_renderer.hpp>
#include <rendering_engine/hair/hair_simulator.hpp>
#include <rendering_engine/lighting/baked_lighting.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/global_distance_field_volume.hpp>
#include <rendering_engine/lighting/light_functions.hpp>
#include <rendering_engine/lighting/light_profiles.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/lighting/reflection_probe_atlas.hpp>
#include <rendering_engine/lighting/surface_cache.hpp>
#include <rendering_engine/materials/grid_material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/particles/particle_passes.hpp>
#include <rendering_engine/particles/particle_system.hpp>
#include <rendering_engine/passes/aerial_perspective_pass.hpp>
#include <rendering_engine/passes/ambient_occlusion_pass.hpp>
#include <rendering_engine/passes/atmosphere_pass.hpp>
#include <rendering_engine/passes/depth_prepass.hpp>
#include <rendering_engine/passes/distance_field_lighting_pass.hpp>
#include <rendering_engine/passes/dynamic_irradiance_pass.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/light_cluster_pass.hpp>
#include <rendering_engine/passes/local_shadow_pass.hpp>
#include <rendering_engine/passes/order_independent_transparency_pass.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/path_tracer_pass.hpp>
#include <rendering_engine/passes/post/auto_exposure_pass.hpp>
#include <rendering_engine/passes/post/bloom_pass.hpp>
#include <rendering_engine/passes/post/copy_frame_generator.hpp>
#include <rendering_engine/passes/post/depth_of_field_pass.hpp>
#include <rendering_engine/passes/post/display_output_pass.hpp>
#include <rendering_engine/passes/post/distance_field_debug_pass.hpp>
#include <rendering_engine/passes/post/frame_generator.hpp>
#include <rendering_engine/passes/post/fsr2_pass.hpp>
#include <rendering_engine/passes/post/fsr3_frame_generator.hpp>
#include <rendering_engine/passes/post/fsr3_frame_interpolation_constants.hpp>
#include <rendering_engine/passes/post/fxaa_pass.hpp>
#include <rendering_engine/passes/post/light_cluster_heatmap_pass.hpp>
#include <rendering_engine/passes/post/motion_blur_pass.hpp>
#include <rendering_engine/passes/post/reactive_mask_pass.hpp>
#include <rendering_engine/passes/post/surface_cache_debug_pass.hpp>
#include <rendering_engine/passes/post/taa_pass.hpp>
#include <rendering_engine/passes/post/temporal_upscaler.hpp>
#include <rendering_engine/passes/post/tonemap_pass.hpp>
#include <rendering_engine/passes/post/variable_rate_shading_pass.hpp>
#include <rendering_engine/passes/post/velocity_pass.hpp>
#include <rendering_engine/passes/post/volumetric_fog_pass.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/passes/ray_traced_reflection_pass.hpp>
#include <rendering_engine/passes/ray_traced_shadow_pass.hpp>
#include <rendering_engine/passes/scene_pass.hpp>
#include <rendering_engine/passes/screen_probe_pass.hpp>
#include <rendering_engine/passes/screen_space_reflection_pass.hpp>
#include <rendering_engine/passes/shadow_pass.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/passes/skybox_pass.hpp>
#include <rendering_engine/passes/subsurface_scattering_pass.hpp>
#include <rendering_engine/passes/surface_cache_capture_pass.hpp>
#include <rendering_engine/passes/ui_draw_recorder.hpp>
#include <rendering_engine/passes/ui_pass.hpp>
#include <rendering_engine/passes/virtual_shadow_pass.hpp>
#include <rendering_engine/passes/virtual_texture_feedback_pass.hpp>
#include <rendering_engine/passes/volumetric_clouds_pass.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/upscaler_selection.hpp>
#include <rendering_engine/volumes/fluid_simulator.hpp>
#include <rendering_engine/volumes/volume_grids.hpp>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>

namespace
{
    // Brackets the frame the renderer records on its world (see
    // render_world::begin_frame).
    class world_frame_scope
    {
    public:
        explicit world_frame_scope(rendering_engine::render_world& world) : m_world{world}
        {
            m_world.begin_frame();
        }

        world_frame_scope(const world_frame_scope&) = delete;
        world_frame_scope& operator=(const world_frame_scope&) = delete;

        ~world_frame_scope()
        {
            m_world.end_frame();
        }

    private:
        rendering_engine::render_world& m_world;
    };

    // The renderer's post settings for the values core::load_settings resolved
    // at startup (settings.json, the ALPHAENGINE_* variables, the command
    // line). The two structs mirror each other field for field; post_settings
    // is the live-tunable surface (renderer::set_post_settings), while
    // post_process_settings is just the resolved startup configuration.
    rendering_engine::post_settings startup_post_settings(const rendering_engine::post_process_settings& source)
    {
        rendering_engine::post_settings settings{};
        settings.exposure = source.exposure;
        switch (source.tonemap)
        {
        case rendering_engine::tonemap_curve::none:
            settings.tonemap_op = rendering_engine::tonemap_operator::none;
            break;
        case rendering_engine::tonemap_curve::reinhard:
            settings.tonemap_op = rendering_engine::tonemap_operator::reinhard;
            break;
        case rendering_engine::tonemap_curve::aces:
            settings.tonemap_op = rendering_engine::tonemap_operator::aces;
            break;
        }

        settings.ambient_occlusion.enabled = source.ambient_occlusion;
        settings.ambient_occlusion.radius = source.ambient_occlusion_radius;
        settings.ambient_occlusion.intensity = source.ambient_occlusion_intensity;
        switch (source.ambient_occlusion_quality)
        {
        case rendering_engine::ambient_occlusion_level::low:
            settings.ambient_occlusion.quality = rendering_engine::ambient_occlusion_quality::low;
            break;
        case rendering_engine::ambient_occlusion_level::medium:
            settings.ambient_occlusion.quality = rendering_engine::ambient_occlusion_quality::medium;
            break;
        case rendering_engine::ambient_occlusion_level::high:
            settings.ambient_occlusion.quality = rendering_engine::ambient_occlusion_quality::high;
            break;
        }

        settings.screen_space_reflections.enabled = source.screen_space_reflections;
        settings.screen_space_reflections.max_distance = source.screen_space_reflection_max_distance;
        settings.screen_space_reflections.thickness = source.screen_space_reflection_thickness;
        settings.screen_space_reflections.max_roughness = source.screen_space_reflection_max_roughness;
        settings.screen_space_reflections.max_steps = static_cast<int>(source.screen_space_reflection_steps);

        settings.volumetric.enabled = source.volumetric_fog;
        settings.volumetric.density_scale = source.volumetric_fog_density_scale;
        settings.volumetric.anisotropy = source.volumetric_fog_anisotropy;
        settings.volumetric.max_distance = source.volumetric_fog_max_distance;
        settings.volumetric.steps = static_cast<int>(source.volumetric_fog_steps);
        settings.volumetric.intensity = source.volumetric_fog_intensity;

        settings.depth_of_field.enabled = source.depth_of_field;
        settings.depth_of_field.max_radius = source.depth_of_field_max_radius;
        switch (source.depth_of_field_quality)
        {
        case rendering_engine::depth_of_field_level::low:
            settings.depth_of_field.quality = rendering_engine::depth_of_field_quality::low;
            break;
        case rendering_engine::depth_of_field_level::medium:
            settings.depth_of_field.quality = rendering_engine::depth_of_field_quality::medium;
            break;
        case rendering_engine::depth_of_field_level::high:
            settings.depth_of_field.quality = rendering_engine::depth_of_field_quality::high;
            break;
        }

        settings.motion_blur.enabled = source.motion_blur;
        settings.motion_blur.intensity = source.motion_blur_intensity;
        settings.motion_blur.samples = static_cast<int>(source.motion_blur_samples);
        settings.motion_blur.max_radius = source.motion_blur_max_radius;

        settings.bloom.enabled = source.bloom;
        settings.bloom.threshold = source.bloom_threshold;
        settings.bloom.knee = source.bloom_knee;
        settings.bloom.strength = source.bloom_strength;

        settings.auto_exposure.enabled = source.auto_exposure;
        settings.auto_exposure.min_ev = source.auto_exposure_min_ev;
        settings.auto_exposure.max_ev = source.auto_exposure_max_ev;
        settings.auto_exposure.speed_up = source.auto_exposure_speed_up;
        settings.auto_exposure.speed_down = source.auto_exposure_speed_down;
        settings.auto_exposure.compensation = source.auto_exposure_compensation;

        settings.subsurface.enabled = source.subsurface_scattering;
        settings.subsurface.quality = source.subsurface_scattering_quality;

        settings.grading.lut = source.grading_lut;
        settings.grading.intensity = source.grading_intensity;

        settings.lens_flare.enabled = source.lens_flare;
        settings.lens_flare.threshold = source.lens_flare_threshold;
        settings.lens_flare.ghost_count = static_cast<int>(source.lens_flare_ghosts);
        settings.lens_flare.ghost_spacing = source.lens_flare_ghost_spacing;
        settings.lens_flare.halo_radius = source.lens_flare_halo_radius;
        settings.lens_flare.halo_strength = source.lens_flare_halo_strength;
        settings.lens_flare.dispersion = source.lens_flare_dispersion;
        settings.chromatic_aberration.enabled = source.chromatic_aberration;
        settings.chromatic_aberration.samples = static_cast<int>(source.chromatic_aberration_samples);
        settings.vignette.enabled = source.vignette;
        settings.vignette.smoothness = source.vignette_smoothness;
        settings.vignette.roundness = source.vignette_roundness;
        settings.film_grain.enabled = source.film_grain;
        settings.film_grain.size = source.film_grain_size;
        settings.film_grain.response = source.film_grain_response;
        settings.sharpen.enabled = source.sharpen;
        settings.sharpen.radius = source.sharpen_radius;

        // taa.enabled starts from graphics.temporal_aa (see init); the
        // feedback is a post setting.
        settings.taa.feedback = source.taa_feedback;
        settings.fxaa.enabled = source.fxaa;
        return settings;
    }
} // namespace

static_assert(rendering_engine::graphics_settings::max_decal_budget == rendering_engine::max_decal_budget,
              "the decal budget setting is bounded by what the light clusters bin");

// The atlas the decals' maps are resampled into, the frame's drawable
// decals with their atlas layers, and the selection of the view being
// rendered, which the light cluster pass packs during the view's prepare.
struct rendering_engine::renderer::decal_state
{
    decal_state(gpu::device& device, uint32_t layer_size) : atlas(device, layer_size) {}

    decal_atlas atlas;
    uint32_t budget{1};

    // The world's drawn decals, gathered once per frame, and those whose
    // maps are in the atlas, in creation order.
    std::vector<const decal_proxy*> drawn;
    std::vector<frame_decal> frame;

    // The view being rendered's decals, selected in begin_view.
    view_decals selected;
};

rendering_engine::renderer::renderer() = default;
rendering_engine::renderer::~renderer() = default;

void rendering_engine::renderer::init(const render_services& services)
{
    LOG_INF("Init Rendering Engine");

    assert(services.device != nullptr && services.events != nullptr &&
           "renderer::init: the device and the event bus are required");
    m_services = services;
    gpu::device& device = *services.device;
    const graphics_settings graphics = services.graphics != nullptr ? *services.graphics : graphics_settings{};

    // What the device runs of the renderer's paths, and what takes its
    // fallback, decided once here for every check below.
    m_feature_plan = plan_render_features(device);
    for (const render_feature_entry* fallback : m_feature_plan.fallbacks())
    {
        LOG_DBG("renderer: %s takes its fallback, as the device lacks %s: %s",
                fallback->name,
                fallback->missing.c_str(),
                fallback->fallback);
    }
    // A device below the full lit path's limits runs only a game that
    // supports it; the rest are told so here, ahead of the first pipeline
    // the device would refuse.
    if (const std::string problem = unsupported_device_problem(m_feature_plan, graphics.reduced_lit_path);
        !problem.empty())
    {
        throw std::runtime_error{problem};
    }
    if (!m_feature_plan.runs(render_feature::full_lit_path))
    {
        LOG_INF("Rendering Engine: the lit surfaces take the reduced path, as the device lacks %s",
                m_feature_plan.entry(render_feature::full_lit_path).missing.c_str());
    }
    // The temporal upscaler, the scale the scene renders at and the bias
    // the surface textures are sampled with, decided once against what the
    // build and the device offer, and set on the device ahead of every
    // texture the passes and the asset cache create, which bake it into
    // their samplers.
    upscaler_availability upscalers;
    upscalers.fsr2_built = true;
    if (graphics.upscaler == upscaler_kind::fsr2)
    {
        upscalers.fsr2_device_problem =
            m_feature_plan.runs(render_feature::fsr2)
                ? std::string{}
                : fsr2_device_problem(device.features().compute,
                                      [&device](gpu::texture_format format) { return device.format_support(format); });
    }
    upscaler_selection upscaler = select_upscaler(graphics, upscalers);
    if (!upscaler.fallback_reason.empty())
    {
        LOG_WRN("Rendering Engine: graphics.upscaler is %s, but %s; temporal AA runs in its place",
                upscaler_kind_name(graphics.upscaler),
                upscaler.fallback_reason.c_str());
        if (!upscalers.fsr2_device_problem.empty() && upscalers.fsr2_device_problem != upscaler.fallback_reason)
        {
            LOG_INF("Rendering Engine: FSR 2 would not run on this device either: %s",
                    upscalers.fsr2_device_problem.c_str());
        }
    }
    if (graphics.render_scale > 0.0f && graphics.render_scale < graphics_settings::min_render_scale)
    {
        LOG_WRN("Rendering Engine: graphics.render_scale %.3f is below the lowest, %.2f, which the scene renders at",
                static_cast<double>(graphics.render_scale),
                static_cast<double>(graphics_settings::min_render_scale));
    }

#if defined(ALPHAENGINE_TOOLS)
    // Tools builds watch the directory the shader library reads its
    // overrides from (the source tree's shaders/, or
    // ALPHAENGINE_SHADER_DIR), when there is one, and the content's asset
    // shaders, and swap an edited shader into every pipeline built from
    // it. Installed before the passes and templates below create their
    // modules, so each registers with it.
    m_shader_hot_reload = std::make_unique<gpu::shader_hot_reload>(device, gpu::shader_library::override_root());
#endif

    // Tell the device about the initial backbuffer dimensions so that
    // begin_render_pass can default the viewport to the full window. The
    // drawable is measured in pixels rather than taken from the settings'
    // logical size: on a high-density display the two differ by the
    // display scale, and the swapchain and render targets follow pixels.
    const uint32_t width = services.drawable_width;
    const uint32_t height = services.drawable_height;
    device.resize_swapchain(width, height);

    // The TAA pass is registered whenever the drawable is not degenerate,
    // and graphics.temporal_aa is only whether it starts enabled:
    // set_post_settings switches it at runtime, and the projection jitter
    // the scene pass applies and the velocity pass's work follow it frame
    // by frame.
    const bool taa_available = width != 0 && height != 0;

    // FSR 2's pass, built ahead of the bias so that FSR 2's bias is set
    // only when its pass runs. Every other outcome, a degenerate drawable
    // (which has no upscaler's place to fill), a kernel that fails to
    // compile or a pipeline the device refuses, takes temporal AA's bias,
    // with temporal AA in the upscaler's place wherever there is one. The
    // pass creates no texture until a view upscales, so the bias set below
    // still reaches every surface texture.
    std::unique_ptr<temporal_upscaler> fsr2;
    if (upscaler.upscaler == upscaler_kind::fsr2)
    {
        if (taa_available)
        {
            try
            {
                fsr2 = std::make_unique<fsr2_pass>(device, width, height);
            }
            catch (const std::exception& e)
            {
                LOG_WRN("Rendering Engine: graphics.upscaler is fsr2, but its passes could not be built (%s); "
                        "temporal AA runs in its place",
                        e.what());
            }
        }
        if (fsr2 == nullptr)
        {
            upscaler.upscaler = upscaler_kind::taa;
            upscaler.texture_mip_bias = upscaler_mip_bias(upscaler_kind::taa, upscaler.render_scale);
        }
    }
    const char* const render_scale_source =
        graphics.render_scale > 0.0f ? "set" : upscaler_quality_mode_name(graphics.upscaler_quality);
    if (taa_available)
    {
        LOG_INF("Rendering Engine: %s upscaler at render scale %.3f (%s), texture mip bias %.2f",
                upscaler_kind_name(upscaler.upscaler),
                static_cast<double>(upscaler.render_scale),
                render_scale_source,
                static_cast<double>(upscaler.texture_mip_bias));
    }
    else
    {
        LOG_INF("Rendering Engine: no temporal upscaler, the drawable is empty; render scale %.3f (%s), texture "
                "mip bias %.2f",
                static_cast<double>(upscaler.render_scale),
                render_scale_source,
                static_cast<double>(upscaler.texture_mip_bias));
    }
    device.set_texture_lod_bias(upscaler.texture_mip_bias);

    // The morph kernel is built here rather than on the first morphed mesh,
    // so it does not stall that frame.
    m_mesh_draws.init(device);

    // Report the drawable's aspect to the world, whose camera owners hand
    // it to their cameras — the ones already there and any added later —
    // so the projection always matches the drawable. The fallback aspect
    // stands in while the drawable is empty.
    m_world.set_drawable_aspect(drawable_aspect_ratio(width, height, services.fallback_aspect));

    // Keep the swapchain extent, the off-screen targets and the passes in
    // step with the drawable as the window is resized, maximised, restored
    // or moved across displays. The listener runs from the window's event
    // pump in engine::tick, before the frame is built, so on_resize never
    // recreates a target a command buffer is being recorded against.
    m_window_resized_subscription = services.events->subscribe<core::window_resized>(
        [this](const core::window_resized& e)
        {
            m_services.device->resize_swapchain(e.m_pixel_width, e.m_pixel_height);
            on_resize(e.m_pixel_width, e.m_pixel_height);
        });

    // The main view renders at the render scale of the backbuffer; every
    // view's targets are made the first frame it renders, at its size.
    m_render_scale = upscaler.render_scale;
    m_target_width = width;
    m_target_height = height;
    m_render_width = scaled_extent(width, m_render_scale);
    m_render_height = scaled_extent(height, m_render_scale);

    // The attachment formats the passes that draw material pipelines
    // render into: the scene and skybox passes a view's HDR scene target,
    // the depth pre-pass its depth alone, the UI and debug passes the
    // backbuffer without depth. Every material pipeline is compiled for
    // the ones it fits as it is created, ahead of its first draw, and none
    // of them depends on the drawable's size, so a resize compiles
    // nothing.
    services.device->prewarm_attachment_formats(
        gpu::attachment_formats::single_color(view_scene_color_format, true, view_scene_depth_format));
    services.device->prewarm_attachment_formats(gpu::attachment_formats::depth_only(view_scene_depth_format));
    services.device->prewarm_attachment_formats(gpu::attachment_formats::backbuffer(false));
    // A world panel's UI draws into a render texture, with no depth.
    services.device->prewarm_attachment_formats(gpu::attachment_formats::single_color(render_texture::format));
    // In HDR output the UI and debug passes draw into the composition
    // target instead; a start in HDR output compiles their pipelines for
    // it too, and switching it on later compiles them at the first draw.
    if (graphics.hdr_output != hdr_output_mode::off)
    {
        services.device->prewarm_attachment_formats(gpu::attachment_formats::single_color(composition_format));
    }

    // Construct the built-in passes first — each pass owns the
    // per-frame bind-group layout its matching material reads at
    // pipeline-create time. No pass is handed another: everything one
    // hands the next (the shadow maps and fits, the scene pass's view and
    // draw list, the motion vectors, the TAA resolve, the eye adaptation,
    // the HDR image motion blur replaces) travels through the frame's
    // resource store (see passes/frame_resources.hpp), and the targets
    // they draw into are the renderer's, published there every frame.
    //
    // The shadow passes cull the frame's mesh draws, like the scene pass,
    // and size their maps and biases from the shadow settings, fixed at
    // startup: the directional cascades and the atlas of the view's
    // shadowed point and spot lights, which the scene pass samples the same
    // frame.
    const shadow_settings shadow_config = services.shadows != nullptr ? *services.shadows : shadow_settings{};
    // The sun casts through the virtual shadow map in the cascades' place
    // when the settings ask for it, under the cascades' pass name.
    std::unique_ptr<pass> shadow;
    if (shadow_config.virtual_shadow_maps)
    {
        shadow = std::make_unique<virtual_shadow_pass>(device, shadow_config, graphics.gpu_culling);
    }
    else
    {
        shadow = std::make_unique<shadow_pass>(device, shadow_config, graphics.gpu_culling);
    }
    // With the virtual shadow map the spot and point lights cast through its
    // pool, and the atlas keeps the area lights.
    shadow_settings atlas_config = shadow_config;
    if (shadow_config.virtual_shadow_maps)
    {
        atlas_config.max_shadowed_spot_lights = 0;
        atlas_config.max_shadowed_point_lights = 0;
    }
    auto local_shadow = std::make_unique<local_shadow_pass>(device, atlas_config, graphics.gpu_culling);
    // Above the parallel draw threshold the scene pass records its draws
    // from the job pool's workers (Vulkan only); 0 keeps it serial.
    const uint32_t parallel_draw_threshold = graphics.parallel_draw_threshold;
    // The scene pass packs at most the budget's local lights, which the
    // per-frame selection keeps to.
    m_local_light_budget = std::max(graphics.local_light_budget, 1u);
    auto scene = std::make_unique<scene_pass>(
        device, services.jobs, &m_render_stats, parallel_draw_threshold, m_local_light_budget, graphics.gpu_culling);
    // The lightmaps the meshes are drawn with, in pages of the configured
    // size, at most the configured number of them.
    m_baked_lighting = std::make_unique<baked_lighting>(device, graphics.lightmap_page_size, graphics.lightmap_pages);
    if (m_feature_plan.runs(render_feature::light_profiles))
    {
        m_light_profiles = std::make_unique<light_profile_atlas>(device);
    }
    if (m_feature_plan.runs(render_feature::light_functions))
    {
        m_light_functions = std::make_unique<light_function_atlas>(device);
    }
    m_volumes = std::make_unique<volume_grid_buffer>(device);
    m_fluids = std::make_unique<fluid_simulator>(device);
    m_hair = std::make_unique<hair_simulator>(device);
    // A view draws at most the budget's decals, whose maps the atlas holds
    // in layers of the configured size.
    m_decals = std::make_unique<decal_state>(device, graphics.decal_atlas_size);
    m_decals->budget = std::clamp(graphics.decal_budget, 1u, max_decal_budget);
    // The optional depth pre-pass lays the opaque depth down over the
    // scene pass's own draw list and per-frame group. It is always
    // registered and records nothing while disabled, so set_depth_prepass
    // can flip it at runtime.
    auto depth_pre = std::make_unique<depth_prepass>(device);
    m_depth_prepass_enabled = graphics.depth_prepass;
    m_surface_target = graphics.surface_target;
    if (graphics.ray_traced_shadows)
    {
        if (m_feature_plan.runs(render_feature::ray_traced_shadows))
        {
            m_ray_traced_shadows = true;
            LOG_INF("renderer: the sun's shadow is ray traced");
        }
        else
        {
            LOG_WRN("renderer: ray-traced shadows asked for, but the device lacks %s; the shadow maps stay",
                    m_feature_plan.entry(render_feature::ray_traced_shadows).missing.c_str());
        }
    }
    if (graphics.ray_traced_reflections)
    {
        if (m_feature_plan.runs(render_feature::ray_traced_reflections))
        {
            m_ray_traced_reflections = true;
            LOG_INF("renderer: the reflections are ray traced");
        }
        else
        {
            LOG_WRN("renderer: ray-traced reflections asked for, but the device lacks %s; the reflections stay as "
                    "they are",
                    m_feature_plan.entry(render_feature::ray_traced_reflections).missing.c_str());
        }
    }
    // The dynamic irradiance volumes update their probes where the plan
    // runs them (ray queries, compute and rgba16_float storage for the
    // baked lighting's pages); elsewhere they light with their baked probes,
    // the plan's fallback, which the plan logged above.
    if (graphics.dynamic_gi && m_feature_plan.runs(render_feature::dynamic_irradiance))
    {
        m_dynamic_gi = m_baked_lighting->enable_dynamic_volumes();
    }
    // The reflections, like the dynamic volumes, light what their rays hit
    // and need the scene's surfaces to.
    // Dynamic global illumination's screen probes trace the scene and its
    // surfaces too, where the device has ray queries and keeps the surface
    // cache they read; elsewhere, or when the settings ask, they trace the
    // global distance field, which then runs whatever its own setting says.
    const bool dynamic_global_illumination = graphics.global_illumination == global_illumination_mode::dynamic;
    const bool screen_probes = dynamic_global_illumination && m_feature_plan.runs(render_feature::screen_probes) &&
                               !graphics.screen_probes_distance_field;
    const bool screen_probe_field = dynamic_global_illumination && !screen_probes &&
                                    m_feature_plan.runs(render_feature::surface_cache) &&
                                    m_feature_plan.runs(render_feature::distance_fields);
    // The path tracer walks the hardware scene, with its surfaces, where the
    // device traces rays, the settings do not ask for the software one and
    // its hardware traversal could be built; the scene is made for it only
    // then.
    const bool hardware_paths = m_feature_plan.runs(render_feature::path_tracer_hardware);
    std::unique_ptr<path_tracer_pass> path_tracer;
    if (graphics.path_tracer > 0)
    {
        path_tracer_settings tracer{};
        tracer.samples = graphics.path_tracer;
        tracer.map_array = graphics.path_tracer_map_array;
        path_tracer = std::make_unique<path_tracer_pass>(device,
                                                         m_world,
                                                         tracer,
                                                         hardware_paths && graphics.path_tracer_traversal !=
                                                                               path_tracer_traversal_mode::software);
    }
    m_path_tracer_hardware = path_tracer != nullptr && path_tracer->supported() && path_tracer->can_use_hardware();
    if (graphics.path_tracer > 0 && !hardware_paths &&
        graphics.path_tracer_traversal == path_tracer_traversal_mode::hardware)
    {
        LOG_WRN("renderer: the path tracer's hardware traversal asked for, but the device has no ray queries; its "
                "rays walk the software hierarchy");
    }
    if (m_ray_traced_shadows || m_ray_traced_reflections || m_dynamic_gi || screen_probes || m_path_tracer_hardware)
    {
        // The path tracer sees every mesh its software hierarchy would,
        // those that cast no shadow among them, which the other effects'
        // rays pass by through their mask.
        m_ray_tracing = std::make_unique<ray_tracing_scene>(device,
                                                            m_dynamic_gi || m_ray_traced_reflections || screen_probes ||
                                                                m_path_tracer_hardware,
                                                            m_path_tracer_hardware,
                                                            m_path_tracer_hardware && path_tracer->reads_maps());
    }
    if (m_path_tracer_hardware)
    {
        path_tracer->set_hardware_scene(m_ray_tracing.get());
    }
    // The global distance field, on a device with compute; the asset cache
    // then builds the fields of the rigid meshes that arrive without one.
    if (graphics.distance_fields || screen_probe_field)
    {
        if (m_feature_plan.runs(render_feature::distance_fields))
        {
            m_global_distance_field =
                std::make_unique<global_distance_field_volume>(device, graphics.distance_field_bricks);
            if (!m_global_distance_field->supported())
            {
                m_global_distance_field.reset();
            }
        }
        if (m_global_distance_field != nullptr)
        {
            LOG_INF("renderer: a global distance field of %u levels runs around the camera",
                    global_distance_field_levels);
            if (m_services.assets != nullptr)
            {
                m_services.assets->set_distance_fields(true);
            }
        }
        else
        {
            LOG_WRN("renderer: distance fields asked for, but the device cannot compose them; they stay off");
        }
    }
    m_split_submit = graphics.split_submit;
    // The passes that can run on the async compute queue run there when
    // the device has one of its own (auto) or always (on), as work on the
    // graphics queue with the same synchronisation when it has none.
    const bool async_compute =
        graphics.async_compute == async_compute_mode::on ||
        (graphics.async_compute == async_compute_mode::automatic && m_feature_plan.runs(render_feature::async_compute));
    m_passes.set_async_compute(async_compute);
    LOG_INF("Rendering Engine: async compute %s (%s, %s)",
            async_compute ? "on" : "off",
            async_compute_mode_name(graphics.async_compute),
            m_feature_plan.runs(render_feature::async_compute) ? "the device has an async compute queue"
                                                               : "no async compute queue");
    // The material library below is built against the same per-frame
    // layout the scene pass binds at slot 0, and so is the volumetric
    // fog's march.
    const gpu::bind_group_layout scene_frame_layout = scene->frame_bind_group_layout();
    // The surface cache of dynamic global illumination, on a device with
    // compute; the asset cache then places the cards of the rigid meshes
    // that arrive without them.
    if (graphics.global_illumination == global_illumination_mode::dynamic)
    {
        if (m_feature_plan.runs(render_feature::surface_cache))
        {
            m_surface_cache = std::make_unique<rendering_engine::surface_cache>(device,
                                                                                scene_frame_layout,
                                                                                graphics.surface_cache_resolution,
                                                                                graphics.surface_cache_capture_budget,
                                                                                graphics.surface_cache_lighting_budget);
            if (!m_surface_cache->supported())
            {
                m_surface_cache.reset();
            }
        }
        if (m_surface_cache != nullptr)
        {
            LOG_INF("renderer: dynamic global illumination keeps a surface cache of %u texels a side",
                    m_surface_cache->plan().atlas_size());
            if (m_services.assets != nullptr)
            {
                m_services.assets->set_surface_cards(true);
            }
        }
        else
        {
            LOG_WRN("renderer: dynamic global illumination asked for, but the device cannot keep a surface cache; "
                    "the lighting stays baked");
        }
        m_screen_probes =
            m_surface_cache != nullptr && screen_probes && m_ray_tracing != nullptr && m_ray_tracing->has_surfaces();
        m_screen_probe_field = m_surface_cache != nullptr && !m_screen_probes && m_global_distance_field != nullptr;
        if (m_screen_probe_field)
        {
            LOG_INF("renderer: the screen probes of dynamic global illumination trace the global distance field");
        }
        else if (m_surface_cache != nullptr && !m_screen_probes)
        {
            LOG_WRN("renderer: the device can trace neither rays nor the global distance field; the screen probes "
                    "of dynamic global illumination do not run and the lighting stays baked");
        }
        // While the probes run, the lightmaps and the volumes' baked probes
        // do not feed the diffuse light; the dynamic volumes still do.
        m_baked_lighting->set_dynamic_only(m_screen_probes || m_screen_probe_field);
    }
    // The skybox composites the environment cube map into the HDR target
    // where no geometry was drawn; dormant while the world has none.
    auto skybox = std::make_unique<skybox_pass>(device);
    // Volumetric fog marches the height-fog medium toward the finalised
    // scene depth and blends its lit haze and light shafts over the HDR
    // target, ahead of bloom and tonemap so they treat it like the rest of
    // the scene; it draws nothing until post_settings::volumetric enables
    // it.
    auto volumetric_fog = std::make_unique<volumetric_fog_pass>(device, scene_frame_layout, width, height);
    // Per-pixel motion vectors, the camera's reconstructed from the scene
    // depth and the moved draws' drawn over it, drive the TAA history
    // reprojection and motion blur; the pass is always
    // built, since motion blur can be switched on at runtime, and draws
    // only while one of the two consumes it.
    auto velocity = std::make_unique<velocity_pass>(device, width, height);
    // Variable-rate shading: each tile of the frame's picture classified
    // into the rate the scene pass's opaque draws shade it at the next
    // frame, where the device reads a shading rate image.
    std::unique_ptr<variable_rate_shading_pass> variable_rate_shading;
    if (graphics.variable_rate_shading)
    {
        const gpu::device_features& features = device.features();
        variable_rate_shading = std::make_unique<variable_rate_shading_pass>(device,
                                                                             vrs_classification{
                                                                                 .allow_4x4 = true,
                                                                             });
        if (variable_rate_shading->supported() && variable_rate_shading->uses_rate_maps())
        {
            scene->set_variable_rate_shading(variable_rate_shading.get());
            LOG_INF("renderer: variable-rate shading on: the opaque queue draws through a rasterization rate map "
                    "built from %ux%u-pixel tiles' rates, collapsed to columns and rows",
                    variable_rate_shading->tile(),
                    variable_rate_shading->tile());
        }
        else if (variable_rate_shading->supported())
        {
            scene->set_variable_rate_shading(variable_rate_shading.get());
            LOG_INF("renderer: variable-rate shading on: the opaque draws read a shading rate image of %ux%u-pixel "
                    "tiles, at rates up to %s",
                    features.shading_rate_tile_size,
                    features.shading_rate_tile_size,
                    features.shading_rate_4x4 ? "4x4" : "2x2");
        }
        else
        {
            LOG_INF("renderer: variable-rate shading asked for, but the device %s; everything shades at full rate",
                    features.variable_rate_shading ? "sets a rate per draw alone, without a shading rate image"
                                                   : "has no variable-rate shading");
            variable_rate_shading.reset();
        }
    }
    [[maybe_unused]] const variable_rate_shading_pass* rates = variable_rate_shading.get();
    // The temporal upscaler, FSR 2 when it was built above and temporal
    // AA otherwise, resolves the projection-jittered frames the scene pass
    // produces (Halton sub-pixel offsets from frame_context::jitter,
    // published only while this is registered) into a stable,
    // supersampled HDR image, which it hands the passes after it as the
    // scene colour, so motion blur, bloom, auto exposure and tonemap all
    // see the resolved image.
    std::unique_ptr<temporal_upscaler> taa = std::move(fsr2);
    if (taa == nullptr && taa_available)
    {
        taa = std::make_unique<taa_pass>(device, width, height);
    }
    // The depth of field blurs the upscaled HDR image, in place, by the
    // active camera's lens (see depth_of_field_pass.hpp for why it runs
    // after the temporal upscaler, at the output resolution).
    auto depth_of_field = std::make_unique<depth_of_field_pass>(device, width, height);
    // Motion blur smears the HDR image along those vectors into a target
    // of its own, which it hands the passes after it in place of the scene
    // colour; bloom blurs the bright pixels of that image back into it,
    // auto exposure meters it and tonemap maps it (exposed, graded) to the
    // LDR target.
    auto motion_blur = std::make_unique<motion_blur_pass>(device, width, height);
    auto bloom = std::make_unique<bloom_pass>(device, width, height);
    auto auto_exposure = std::make_unique<auto_exposure_pass>(device);
    auto tonemap = std::make_unique<tonemap_pass>(device);
    // FXAA closes the post chain: it samples the LDR target and writes it
    // into the view's output, anti-aliased when temporal AA is off (FXAA
    // is its alternative, not a pass after it) and copied otherwise.
    auto fxaa = std::make_unique<fxaa_pass>(device);
    // The UI pass owns the pixel-space projection the ui template reads at
    // slot 0; it follows the drawable through pass::resize.
    auto ui = std::make_unique<ui_pass>(device, width, height);
    const gpu::bind_group_layout ui_frame_layout = ui->frame_bind_group_layout();
    // The world panels' canvases draw through the same UiFrame layout as the screen.
    m_canvas_recorder = std::make_unique<ui_draw_recorder>(device, ui_frame_layout);
#if defined(ALPHAENGINE_TOOLS)
    // The debug pass draws the overlay mesh proxies and the editor's ImGui
    // frame on top of the game UI, binding the scene pass's unjittered
    // camera group so the gizmos project without the TAA jitter.
    auto debug = std::make_unique<debug_draw::debug_pass>();
#endif

    // Build the material library: one template per built-in type against
    // the per-frame layouts the passes above expose (the 3D templates
    // reserve slot 0 for the scene_pass's per-frame group, the ui template
    // for the ui_pass's), and the built-in instance of each.
    m_materials.init(device, scene_frame_layout, ui_frame_layout);

    // The local reflection probes' atlas and capture: a probe is captured a
    // face per frame through a capture view and blended by the lit
    // materials through the light clusters.
    m_reflection_probes = std::make_unique<reflection_probe_atlas>(
        device, graphics.reflection_probe_resolution, graphics.reflection_probe_budget);

    // The GPU particles: the buffer of the particle budget every playing
    // effect shares, and the kernels and pipelines the particle passes
    // record through.
    m_particles = std::make_unique<particle_system>(device, scene_frame_layout, graphics.particle_budget);
    // The strand hair's ribbons, drawn with the same per-frame group.
    m_hair_renderer = std::make_unique<hair_renderer>(device, scene_frame_layout, shadow_config.resolution);

    // Every built-in pipeline has compiled by now; report how much of it
    // the on-disk SPIR-V cache served (see gpu/shader_compiler.hpp).
    {
        const gpu::shader_cache_stats cache = gpu::shader_cache_statistics();
        LOG_DBG("Shader cache: %u hits, %u misses%s",
                cache.hits,
                cache.misses,
                gpu::shader_cache_directory().empty() ? " (cache disabled)" : "");
    }

    // Register the built-in passes, stage by stage, through the same
    // add_pass anything else uses: the default chain is these
    // registrations, and within a stage the passes run in the order they
    // are added. Game or tool code places its own passes relative to
    // these stages and names (builtin_passes), and disables or removes
    // built-in ones, without an edit here.
    add_pass(std::move(shadow), pass_placement::in(render_stage::shadow));
    add_pass(std::move(local_shadow), pass_placement::in(render_stage::shadow));
    // The hair casts into the cascades once they are drawn.
    add_pass(std::make_unique<hair_shadow_pass>(), pass_placement::in(render_stage::shadow));
    // The light clusters head the scene stage: every lit material the
    // scene pass draws walks its fragment's cluster.
    add_pass(std::make_unique<light_cluster_pass>(device, m_local_light_budget, m_decals->budget),
             pass_placement::in(render_stage::scene));
    // The particles move on beside them, on the async compute queue while
    // it is on; the particle pass draws them once the sky is down.
    add_pass(std::make_unique<particle_simulation_pass>(), pass_placement::in(render_stage::scene));
    add_pass(std::move(depth_pre), pass_placement::in(render_stage::scene));
    // The ambient occlusion works from the pre-pass's depth and hands the
    // scene pass what it shades the ambient light with; it dispatches
    // nothing until post_settings::ambient_occlusion enables it.
    add_pass(std::make_unique<ambient_occlusion_pass>(device), pass_placement::in(render_stage::scene));
    // The dynamic irradiance volumes' probes, updated before the scene pass
    // samples them; it dispatches nothing while the frame has no dynamic
    // volume the renderer updates.
    add_pass(std::make_unique<dynamic_irradiance_pass>(device, graphics.dynamic_gi_probe_budget),
             pass_placement::in(render_stage::scene));
    // The sun's ray-traced shadow, from the same depth, for the scene pass;
    // it dispatches nothing while the renderer builds no ray-tracing scene.
    add_pass(std::make_unique<ray_traced_shadow_pass>(device), pass_placement::in(render_stage::scene));
    // Ambient occlusion and the sun's soft shadow from the global distance
    // field, after the screen-space occlusion and the ray-traced shadow it
    // builds on or gives way to.
    const bool distance_field_shadows =
        graphics.distance_field_shadows && m_feature_plan.runs(render_feature::distance_field_shadows);
    m_distance_field_lighting =
        m_global_distance_field != nullptr && (graphics.distance_field_ao || distance_field_shadows);
    if (m_distance_field_lighting)
    {
        add_pass(std::make_unique<distance_field_lighting_pass>(
                     device, shadow_config.distance, graphics.distance_field_ao, distance_field_shadows),
                 pass_placement::in(render_stage::scene));
    }
    // The ray-traced reflections, traced from the pre-pass's depth and
    // surface target and denoised for the scene pass; it dispatches
    // nothing while the renderer publishes no ray-tracing scene.
    add_pass(std::make_unique<ray_traced_reflection_pass>(device), pass_placement::in(render_stage::scene));
    // Dynamic global illumination's screen probes, traced from the same
    // pre-pass into the surface cache and gathered for the scene pass; it
    // dispatches nothing while the renderer publishes no probe scene.
    add_pass(std::make_unique<screen_probe_pass>(device), pass_placement::in(render_stage::scene));
    // The screen-space reflections hand the scene pass the view's previous
    // frame to trace through, and the history pass records this frame into
    // it once the sky is drawn; both do nothing until
    // post_settings::screen_space_reflections enables them.
    add_pass(std::make_unique<screen_space_reflection_pass>(device), pass_placement::in(render_stage::scene));
    // The atmosphere's tables, with the sky-view table drawn for each view
    // the skybox then draws the atmosphere's sky in, and the air between the
    // camera and the view's surfaces, which the scene pass and the passes
    // over it see them through; inert while no atmosphere is set.
    add_pass(std::make_unique<atmosphere_pass>(device), pass_placement::in(render_stage::scene));
    add_pass(std::make_unique<aerial_perspective_pass>(device), pass_placement::in(render_stage::scene));
    add_pass(std::move(scene), pass_placement::in(render_stage::scene));
    // The surface cache's cards, captured in the primary view with the
    // scene pass's per-frame group; it records nothing without a cache or
    // a card to capture.
    add_pass(std::make_unique<surface_cache_capture_pass>(), pass_placement::in(render_stage::scene));
    add_pass(std::make_unique<surface_cache_lighting_pass>(), pass_placement::in(render_stage::scene));
    // The screen-space subsurface diffusion blurs, in place, the diffuse
    // light the scattering materials hand it apart, before the sky and
    // the particles draw over the scene; it records nothing on a frame
    // without a scattering material or with the diffusion off.
    add_pass(std::make_unique<subsurface_scattering_pass>(device), pass_placement::in(render_stage::scene));
    add_pass(std::move(skybox), pass_placement::in(render_stage::scene));
    // The clouds blend over the sky the skybox drew; inert while the
    // world's cloud layer is disabled.
    add_pass(std::make_unique<volumetric_clouds_pass>(device), pass_placement::in(render_stage::scene));
    // The strand hair, over the sky and the clouds, since a strand thinner
    // than half a pixel blends without writing depth; it records nothing
    // on a frame without hair in view.
    add_pass(std::make_unique<hair_pass>(), pass_placement::in(render_stage::scene));
    // The transparent surfaces that blend order-independently, over the
    // sky and the clouds; records nothing on a frame without one in view.
    add_pass(std::make_unique<order_independent_transparency_pass>(device), pass_placement::in(render_stage::scene));
    // The emitters that collide with the global distance field bounce off
    // it before the particles draw, on the graphics queue the field is
    // composed on, so the simulation's async work joins here as it joins
    // the draw without it; it records nothing while no emitter does or no
    // field is kept.
    add_pass(std::make_unique<particle_field_collision_pass>(), pass_placement::in(render_stage::scene));
    add_pass(std::make_unique<particle_pass>(), pass_placement::in(render_stage::scene));
    add_pass(std::make_unique<reflection_history_pass>(), pass_placement::in(render_stage::scene));
    // The virtual textures' feedback, which also runs the frame's page
    // streaming; it draws only while a virtual texture is drawn.
    if (services.assets != nullptr)
    {
        add_pass(std::make_unique<virtual_texture_feedback_pass>(device, services.assets->virtual_textures()),
                 pass_placement::in(render_stage::scene));
    }
    // Motion vectors are computed from the finalised scene depth, before
    // the post chain consumes the colour.
    if (path_tracer != nullptr)
    {
        if (path_tracer->supported())
        {
            LOG_INF("renderer: path tracing the view to %u samples a pixel through %s",
                    graphics.path_tracer,
                    path_tracer->uses_hardware() ? "the hardware ray-tracing scene" : "a software hierarchy");
            // The software hierarchy is built from the meshes' triangles on
            // the CPU's side; the hardware scene needs none.
            if (services.assets != nullptr && !path_tracer->uses_hardware())
            {
                services.assets->set_trace_geometry(true);
            }
            add_pass(std::move(path_tracer), pass_placement::in(render_stage::scene));
        }
        else
        {
            LOG_WRN("renderer: path tracing asked for, but the device cannot trace in compute; it stays off");
        }
    }
    add_pass(std::move(velocity), pass_placement::in(render_stage::post));
    // The classification measures the scene as drawn, before the temporal
    // upscaler resolves it.
    if (variable_rate_shading)
    {
        add_pass(std::move(variable_rate_shading), pass_placement::in(render_stage::post));
    }
    // The reactive mask FSR 2 reads; culled while nothing reads it.
    add_pass(std::make_unique<reactive_mask_pass>(device, width, height), pass_placement::in(render_stage::post));
    add_pass(std::move(volumetric_fog), pass_placement::in(render_stage::post));
    if (taa)
    {
        add_pass(std::move(taa), pass_placement::in(render_stage::post));
    }
    add_pass(std::move(depth_of_field), pass_placement::in(render_stage::post));
    add_pass(std::move(motion_blur), pass_placement::in(render_stage::post));
    add_pass(std::move(bloom), pass_placement::in(render_stage::post));
    add_pass(std::move(auto_exposure), pass_placement::in(render_stage::post));
    add_pass(std::move(tonemap), pass_placement::in(render_stage::post));
#if defined(ALPHAENGINE_TOOLS)
    // The rates the classification chose, over the tonemapped image.
    if (rates != nullptr && graphics.variable_rate_shading_overlay)
    {
        add_pass(std::make_unique<variable_rate_shading_overlay_pass>(device, *rates),
                 pass_placement::in(render_stage::post));
    }
#endif
    // The light cluster heat map, a debug view over the tonemapped image,
    // stays in the list disabled until a tool turns it on.
    add_pass(std::make_unique<light_cluster_heatmap_pass>(device, scene_frame_layout),
             pass_placement::in(render_stage::post));
    set_pass_enabled(builtin_passes::light_cluster_heatmap, false);
#if defined(ALPHAENGINE_TOOLS)
    // The global distance field's debug view, disabled until the settings
    // or a tool turn it on.
    add_pass(std::make_unique<distance_field_debug_pass>(device), pass_placement::in(render_stage::post));
    set_pass_enabled(builtin_passes::distance_field_debug,
                     graphics.distance_field_debug && m_global_distance_field != nullptr);
    add_pass(std::make_unique<surface_cache_debug_pass>(device), pass_placement::in(render_stage::post));
    set_pass_enabled(builtin_passes::surface_cache_debug, graphics.surface_cache_debug && m_surface_cache != nullptr);
#endif
    add_pass(std::move(fxaa), pass_placement::in(render_stage::post));
    add_pass(std::move(ui), pass_placement::in(render_stage::ui));
#if defined(ALPHAENGINE_TOOLS)
    add_pass(std::move(debug), pass_placement::in(render_stage::overlay));
#endif
    // The display output pass, which encodes the composition target into
    // the swapchain, joins the list the first frame HDR output is on or a
    // UI element asks for a backdrop (update_display_output), so a run with
    // neither runs the passes it always has.
    m_display_output = nullptr;
    m_hdr_output = false;
    m_composed = false;
    // Frame generation runs once a generator is in the list and the device
    // presents twice a frame (set_frame_generator decides): the copy
    // generator where the settings name it, for tests and smoke runs, and
    // otherwise FSR 3's frame interpolation, on a device that presents
    // twice and has what its kernels need. A game may set a generator of
    // its own before its first frame, which says why none runs when none
    // does (render).
    m_frame_generation_asked = graphics.frame_generation;
    m_frame_generation = false;
    m_frame_generator_offered = false;
    m_default_generator_problem.clear();
    m_warned_generation_views = 0;
    m_frame_generation_warning.clear();
    if (m_frame_generation_asked)
    {
        std::unique_ptr<frame_generator> generator;
        if (graphics.frame_generator == frame_generator_kind::copy)
        {
            try
            {
                generator = std::make_unique<copy_frame_generator>(device);
            }
            catch (const std::exception& e)
            {
                LOG_WRN("renderer: the copy frame generator could not be built (%s)", e.what());
            }
            set_frame_generator(std::move(generator));
        }
        else
        {
            const bool intermediate_present = device.features().intermediate_present;
            const std::string problem = fsr3_frame_generation_device_problem(device.features().compute,
                                                                             [&device](gpu::texture_format format)
                                                                             { return device.format_support(format); });
            m_default_generator_problem =
                select_frame_generation(true, true, intermediate_present, problem).fallback_reason;
            if (m_default_generator_problem.empty())
            {
                try
                {
                    generator = std::make_unique<fsr3_frame_generator>(device);
                }
                catch (const std::exception& e)
                {
                    m_default_generator_problem =
                        std::string("FSR 3 frame interpolation could not be built (") + e.what() + ")";
                }
            }
            if (generator != nullptr)
            {
                set_frame_generator(std::move(generator));
            }
        }
    }
    m_hdr_headroom = 1.0f;
    m_hdr_metadata_peak = 0.0f;
    m_logged_headroom = 0.0f;

    // Start the post chain from the persisted values core::load_settings
    // resolved (settings.json, ALPHAENGINE_* variables, command line).
    // Temporal AA starts as graphics.temporal_aa says.
    post_settings startup = startup_post_settings(services.post != nullptr ? *services.post : post_process_settings{});
    startup.taa.enabled = graphics.temporal_aa;
    set_post_settings(startup);

    // The swapchain image, the view's output and the colour-grading table
    // are valid at frame start without an in-frame producer, so they are
    // imported; every other resource a pass reads is produced by a pass
    // before it. The list is validated, and the GPU profiler sized to it,
    // now and again before the first frame after any later change.
    m_passes.import_external(frame_resources::swapchain.name);
    m_passes.import_external(frame_resources::composition.name);
    m_passes.import_external(frame_resources::output.name);
    m_passes.import_external(frame_resources::grading_lut.name);
    m_passes.import_external(frame_resources::reflection_probes.name);
    m_passes.import_external(frame_resources::particles.name);
    m_passes.import_external(frame_resources::surface_cache.name);
    m_passes.import_external(frame_resources::screen_probe_scene.name);
    m_passes.import_external(frame_resources::decal_atlas.name);
    m_passes.import_external(frame_resources::baked_lighting.name);
    m_passes.import_external(frame_resources::light_profiles.name);
    m_passes.import_external(frame_resources::light_functions.name);
    m_passes.import_external(frame_resources::volumes.name);
    m_passes.import_external(frame_resources::fluids.name);
    m_passes.import_external(frame_resources::hair.name);
    m_passes.import_external(frame_resources::hair_draws.name);
    m_passes.import_external(frame_resources::dynamic_irradiance.name);
    rebuild_pass_list();

#if defined(ALPHAENGINE_TOOLS)
    // The editor's ground grid, a mesh proxy the scene pass draws
    // (depth-tested), and the batches the world's debug-draw list is drawn
    // through (see render). Tools-only, like the debug pass the on-top
    // lines need. While temporal AA runs the grid pass draws the grid
    // instead, after the resolve and unjittered (see grid_pass.hpp): it
    // sits right before motion blur, so after the temporal upscaler, the
    // built-in one or one set_temporal_upscaler installs later, and the
    // grid switches between the two as temporal AA does
    // (set_post_settings).
    m_editor_grid = std::make_unique<debug_draw::infinite_grid>(*this);
    add_pass(std::make_unique<debug_draw::grid_pass>(device, scene_frame_layout, m_editor_grid->fade_distance()),
             pass_placement::before(builtin_passes::motion_blur));
    m_editor_grid->set_visible(graphics.ground_grid);
    m_editor_grid->set_after_resolve(temporal_aa_active());
    m_debug_lines = std::make_unique<debug_draw::line_batches>(m_world, device, m_materials);
#endif
}

void rendering_engine::renderer::quit()
{
    // The teardown walks the members from the last declared to the first
    // (see renderer.hpp); the engine takes the device and the window down
    // after it.

    // Stop tracking window resizes before the device the listener
    // resizes goes away.
    m_window_resized_subscription.reset();

#if defined(ALPHAENGINE_TOOLS)
    // Nothing reloads during teardown; the modules it tracks go with
    // their owners below.
    m_shader_hot_reload.reset();

    // Release the ground grid and the debug line batches before the
    // materials and the GPU device they reference; their destructors
    // destroy their proxies and free their geometry.
    m_debug_lines.reset();
    m_editor_grid.reset();
#endif

    // The profiler's query sets go before the device does. Without a
    // device init never ran, and there is nothing to release.
    if (m_services.device != nullptr)
    {
        m_gpu_profiler.shutdown(*m_services.device);
    }

    // Drop the views first — their targets, transients, histories and
    // what every pass keeps for them — then the passes, the built-in ones
    // and any other code registered; the passes own per-frame bind-group
    // layouts referenced by the materials' pipelines.
    m_views.clear();
    m_retired_views.clear();
    m_frame_views.clear();
    m_primary_view = view_key{};
    release_composition();
    m_display_output = nullptr;
    m_canvas_recorder.reset();
    m_canvases_drawn.clear();
    m_passes.clear();
    m_particles.reset();
    m_reflection_probes.reset();
    m_baked_lighting.reset();
    m_light_profiles.reset();
    m_light_functions.reset();
    m_volumes.reset();
    m_fluids.reset();
    m_hair_renderer.reset();
    m_hair.reset();
    m_ray_tracing.reset();
    m_global_distance_field.reset();
    m_surface_cache.reset();
    if (m_services.assets != nullptr)
    {
        m_services.assets->set_distance_fields(false);
        m_services.assets->set_surface_cards(false);
        m_services.assets->set_trace_geometry(false);
    }
    m_pass_list_changed = false;
    m_overlay = nullptr;
    m_frame_lights.clear();
    m_frame_light_keys.clear();
    // The decal atlas's arrays and pipeline go with the device.
    m_decals.reset();

    // The per-proxy buffers and bind groups the mesh and UI draws bind;
    // the skinned and UI groups were built against layouts the materials
    // own.
    if (m_services.device != nullptr)
    {
        m_mesh_draws.release(*m_services.device);
        m_ui_draws.release(*m_services.device);
    }

    // The grading LUT is a cached asset whose texture this handle keeps
    // alive; drop it while the device it is freed through is still up.
    m_grading_lut.reset();
    m_grading_lut_path.clear();

    // Then the material library, whose templates own pipelines that
    // reference the device. Release them before the device tears its
    // pools down.
    m_materials.quit();

    // The atmosphere's environment, which the materials bound, and its
    // model.
    m_world.set_environment(nullptr);
    m_atmosphere_environment.reset();
    m_atmosphere.reset();
    m_user_environment = nullptr;

    m_target_width = 0;
    m_target_height = 0;
    m_render_width = 0;
    m_render_height = 0;

    // Last, the world: withdraw the drawable aspect it hands to attaching
    // cameras, since there is no drawable left to match. Every pass and
    // debug batch that pointed into it is gone.
    m_world.quit();

    // Forget the subsystems init was handed; the owner takes them down
    // next.
    m_services = render_services{};

    LOG_INF("Quit Rendering Engine");
}

void rendering_engine::renderer::render()
{
    PROFILE_SCOPE("render");
    auto& gpu = *m_services.device;

#if defined(ALPHAENGINE_TOOLS)
    // Pick up shader edits between frames: a rebuilt pipeline replaces
    // the old one behind its handle before this frame binds anything,
    // and the old objects are released once the frames using them have
    // retired. Rescans at most about once a second.
    if (m_shader_hot_reload != nullptr)
    {
        m_shader_hot_reload->poll();
    }

    // Everything this frame draws through the debug-draw functions has been
    // recorded: turn the world's debug-draw list into the debug line
    // proxies, before the frame opens and the proxies become draws.
    if (m_debug_lines != nullptr)
    {
        m_debug_lines->capture();
    }
#endif

    // Render space moved since the last frame (render_origin.hpp): the
    // particles, which keep positions on the GPU from frame to frame, move
    // them by the same step. The views' histories keep the origin they
    // were drawn with and move themselves.
    const core::math::vec3 origin_shift = m_world.take_origin_shift();
    if (m_particles != nullptr)
    {
        m_particles->shift_origin(origin_shift);
    }

    // HDR output: the encoding asked of the device, the display output
    // pass and the composition target follow graphics.hdr_output, before
    // the pass list is validated and the frame graph compiles.
    update_display_output();

    // Frame generation asked for and no generator set before the first
    // frame: set_frame_generator warns why none runs, once.
    if (m_frame_generation_asked && !m_frame_generator_offered)
    {
        set_frame_generator(nullptr);
    }

    // A pass added or removed since the last frame: validate the new
    // list and resize the GPU profiler to it before anything records.
    if (m_pass_list_changed)
    {
        rebuild_pass_list();
    }

    // Resolve a changed colour-grading LUT path through the asset cache
    // first, outside the frame like any other asset load (the upload is
    // ordered ahead of the frame that samples it). A no-op while the path
    // is unchanged.
    update_grading_lut();

    // The atmosphere's model and environment, built outside the frame like
    // the environment a script builds.
    update_atmosphere();

    // The frame graph of a list changed between frames (a pass enabled or
    // disabled) and the transients it allocates, at the target size: a
    // change creates them anew before the frame opens, so the passes see
    // new handles in this frame's store and rebuild what they built over
    // the old ones, which the device releases once no frame uses them.
    // The frame's views come first, so each view's targets and transients
    // follow its size before the frame opens.
    const bool recompiled = m_passes.compile_if_changed();
    // The probes' schedule follows the world's probes and picks the face
    // captured this frame, whose capture view the views then include.
    m_reflection_probes->update(m_world);
    collect_views();
    const bool reallocated = update_views();
#if defined(ALPHAENGINE_TOOLS)
    if (recompiled || reallocated)
    {
        LOG_DBG("Rendering Engine: %s", frame_graph_dump().c_str());
    }
#else
    (void)recompiled;
    (void)reallocated;
#endif

    // Open the device frame before anything below touches GPU-visible
    // memory. The device blocks here until the frame that last recorded
    // into this frame's slot has finished and then frees the resources
    // whose destruction it deferred while a command buffer could still
    // reference them, and releases the upload-buffer slices of that
    // frame. Neither the per-frame constants the passes upload during the
    // walk (gpu::device::allocate_upload) nor their writes to dynamic_data
    // buffers, which land in this slot's copy, can then race a frame still
    // in flight.
    {
        PROFILE_SCOPE("gpu begin_frame");
        gpu.begin_frame();
    }
    m_in_frame = true;
    // The passes hold pointers into the world's proxies until render()
    // returns, however it returns.
    const world_frame_scope world_frame{m_world};

    // A material graph edited to new declarations registers its template
    // again here, with the frame open and no pass recording yet, so every
    // pass draws its instances through the new template.
    m_materials.apply_graph_edits();

    // Standard materials sampling shared texture assets rebuild their
    // bind group when an asset's texture was replaced since (an
    // asynchronous load resolved in asset_cache::pump, or a debug hot
    // reload swapped it). Here, with the frame open and no pass recording
    // yet, the old group is released safely and every pass binds the new
    // one.
    m_materials.refresh_texture_assets();

    // The ready reflection probes' records, which every view's light
    // clusters and lit materials read.
    m_reflection_probes->upload();

    // The previous frame's work has retired (or its queries are polled
    // without waiting), so its per-pass timestamps can be read now.
    m_gpu_profiler.resolve(gpu);

    // The mesh and UI proxies become this frame's draw lists, in proxy
    // order: the instance snapshots, joint palettes and UI quads the
    // extraction captured are uploaded here, with the frame open and
    // before any pass prepares.
    // The spatial index first takes in every proxy the extraction (or
    // the debug line batches) changed, deriving the culling boxes the
    // draws carry and the passes cull by.
    m_world.update_spatial_index();
    // Each mesh with levels of detail draws the one its size in the active
    // camera's view calls for.
    const lod_view lod = make_lod_view(m_world.camera(m_world.active_camera()),
                                       static_cast<float>(m_target_height),
                                       m_services.graphics != nullptr ? m_services.graphics->lod_error_pixels : 0.0f);
    if (m_baked_lighting != nullptr)
    {
        m_baked_lighting->update(m_world);
    }
    m_mesh_draws.set_cluster_culling(m_services.graphics == nullptr || m_services.graphics->cluster_culling);
    m_mesh_draws.set_mesh_shaders(m_services.graphics == nullptr || m_services.graphics->mesh_shaders);
    m_mesh_draws.build(m_world, gpu, lod, m_baked_lighting.get());
    m_ui_draws.build(m_world, gpu);

    // Capture what every view of the frame shares once, so passes cannot
    // disagree about it mid-frame: the enabled lights, gathered in the
    // order the scene pass packs them, the draw lists, the clock and the
    // settings.
    m_world.collect_enabled_lights(m_frame_lights, m_frame_light_keys);
    if (m_light_profiles != nullptr)
    {
        m_light_profiles->update(m_frame_lights);
    }
    if (m_light_functions != nullptr)
    {
        m_light_functions->update(m_frame_lights);
    }
    if (m_volumes != nullptr)
    {
        m_volumes->update(m_world);
    }
    frame_context frame{};
    frame.lights = m_frame_lights;
    frame.scene_draws = m_mesh_draws.scene_draws();
    frame.subsurface_draws = std::any_of(frame.scene_draws.begin(),
                                         frame.scene_draws.end(),
                                         [](const mesh_draw& draw)
                                         {
                                             return draw.drawable && draw.item.mat != nullptr &&
                                                    (draw.item.mat->variant_key().keywords &
                                                     keyword_bit(material_keyword::use_subsurface)) != 0;
                                         });
    frame.draw_records = m_mesh_draws.draws_buffer();
    frame.lod_error_pixels = m_services.graphics != nullptr ? m_services.graphics->lod_error_pixels : 1.0f;
    frame.overlay_draws = m_mesh_draws.overlay_draws();
    frame.jobs = m_services.jobs;
    frame.ui_draws = m_ui_draws.draws();
    frame.overlay = m_overlay;
    frame.world = &m_world;
    frame.render_origin = m_world.render_origin();
    frame.frame_index = m_frame_index;
    // The engine clock ticked at the top of this frame. The frame is drawn
    // on real time, whatever the game's time scale, so the effects that
    // adapt over time (auto-exposure) keep running while the game is paused.
    if (m_services.time != nullptr)
    {
        frame.time_seconds = static_cast<float>(m_services.time->total_time());
        frame.delta_seconds = static_cast<float>(m_services.time->unscaled_delta_time());
    }
    frame.fog = m_world.fog();
    frame.atmosphere.model = m_atmosphere.get();
    frame.atmosphere.revision = m_atmosphere_revision;
    frame.clouds = m_world.clouds();
    frame.cloud_offset = m_cloud_drift.advance(frame.clouds, frame.time_seconds, m_world.wind(), m_world.wind_time());
    frame.depth_prepass = m_depth_prepass_enabled;
    m_post_settings.taa.enabled = temporal_aa_active();
    frame.post = m_post_settings;

    // One encoder records the frame — each pass in a debug group — then
    // submits. Each view prepares and records the shadow, scene and post
    // stages in turn, every pass's prepare before any of the view's
    // records, so a pass may keep its state for the view in members
    // between the two; then the UI and overlay stages prepare and record
    // once, over the swapchain. The GPU profiler brackets the first view's
    // passes and the once-per-frame ones, one timing per pass.
    const size_t view_stages_end = m_passes.first_index_of(render_stage::generation);
    // The frame generator walks once, after every view, and the UI, overlay
    // and output stages after it.
    const size_t ui_stages_begin = m_passes.first_index_of(render_stage::ui);
    // A reflection probe's capture view stops before the post chain: its
    // image is the scene's radiance, which the probe stores.
    const size_t capture_stages_end = m_passes.first_index_of(render_stage::post);
    // The primary view: the main view, or the first view on the swapchain,
    // or the first view that is no capture.
    const auto main_view_entry =
        std::find_if(m_frame_views.begin(), m_frame_views.end(), [](const view& v) { return v.key.main(); });
    const auto first_on_swapchain =
        std::find_if(m_frame_views.begin(), m_frame_views.end(), [](const view& v) { return v.on_swapchain(); });
    const auto first_not_capture =
        std::find_if(m_frame_views.begin(), m_frame_views.end(), [](const view& v) { return !v.capture; });
    const size_t primary = static_cast<size_t>((main_view_entry != m_frame_views.end()      ? main_view_entry
                                                : first_on_swapchain != m_frame_views.end() ? first_on_swapchain
                                                                                            : first_not_capture) -
                                               m_frame_views.begin());
    if (primary < m_frame_views.size())
    {
        m_primary_view = m_frame_views[primary].key;
    }
    // The frame generator runs on a frame whose one view on the swapchain
    // draws the whole of it, so the composition it interpolates holds that
    // view's image alone, moved as its depth and motion vectors say.
    bool generation_runs = false;
    const bool suspended = gpu.swapchain_suspended();
    if (m_frame_generation && ui_stages_begin > view_stages_end && !suspended)
    {
        const auto swapchain_views =
            std::count_if(m_frame_views.begin(), m_frame_views.end(), [](const view& v) { return v.on_swapchain(); });
        const view_rect whole{0, 0, m_target_width, m_target_height};
        const frame_generation_views views = frame_generation_views_of(
            static_cast<size_t>(swapchain_views), swapchain_views == 1 && first_on_swapchain->viewport == whole);
        generation_runs = views == frame_generation_views::whole;
        // Each case is warned of once until generation runs again.
        const auto views_bit = static_cast<uint8_t>(1u << static_cast<unsigned>(views));
        if (generation_runs)
        {
            m_warned_generation_views = 0;
        }
        else if ((m_warned_generation_views & views_bit) == 0)
        {
            if (views == frame_generation_views::several)
            {
                LOG_WRN("renderer: frame generation runs with one view drawing the whole swapchain; frames %s, %d "
                        "this frame, are presented as rendered",
                        frame_generation_views_problem(views),
                        static_cast<int>(swapchain_views));
            }
            else
            {
                LOG_WRN("renderer: frame generation runs with one view drawing the whole swapchain; frames %s are "
                        "presented as rendered",
                        frame_generation_views_problem(views));
            }
            m_warned_generation_views = static_cast<uint8_t>(m_warned_generation_views | views_bit);
        }
    }
    frame.frame_generation = generation_runs;
    auto encoder = gpu.create_command_encoder();
    m_gpu_profiler.begin_frame(*encoder);
    // The morphed meshes' vertex streams, written before any view draws
    // them (and skins them, in the passes' vertex stages).
    m_mesh_draws.record_morphs(*encoder);
    // The wireframe edges the frame's draws ask for, on a device that
    // rasterizes no polygon as lines.
    m_mesh_draws.record_wireframe_edges(gpu, *encoder);
    // The scene's acceleration structures, built before any view traces
    // them: every frame while ray-traced shadows or reflections, the screen
    // probes or the path tracer's hardware traversal run, else on a frame
    // with a dynamic irradiance volume to update.
    if (m_ray_tracing != nullptr && (m_ray_traced_shadows || m_ray_traced_reflections || m_screen_probes ||
                                     m_path_tracer_hardware || dynamic_irradiance_runs()))
    {
        m_ray_tracing->update(m_world, *encoder, m_frame_index);
    }
    // The decals' maps reach the atlas before any view samples it.
    resolve_decals(*encoder);
    // So do the light functions, drawn at the frame's time.
    if (m_light_functions != nullptr)
    {
        m_light_functions->draw(*encoder, frame.time_seconds);
    }
    // The world panels' documents reach their render textures before any
    // view samples them.
    record_ui_canvases(*encoder);
    // The global distance field's chunks around the primary view's camera,
    // composed before any view reads them.
    if (m_global_distance_field != nullptr && primary < m_frame_views.size() && m_frame_views[primary].proxy != nullptr)
    {
        const core::math::mat4& eye = m_frame_views[primary].proxy->world;
        m_global_distance_field->update(m_world, core::math::vec3{eye.m[12], eye.m[13], eye.m[14]}, *encoder);
    }
    // The surface cache's tiles and this frame's cards to capture, around
    // the same camera; the capture pass draws them in the primary view.
    if (m_surface_cache != nullptr && primary < m_frame_views.size() && m_frame_views[primary].proxy != nullptr)
    {
        const core::math::mat4& eye = m_frame_views[primary].proxy->world;
        m_surface_cache->update(m_world, core::math::vec3{eye.m[12], eye.m[13], eye.m[14]});
        // The records the screen probes' rays find each instance's cards
        // through, in the ray-tracing scene's instance order.
        if (m_screen_probes)
        {
            m_surface_cache->update_trace_records(m_ray_tracing->instance_keys());
        }
        else if (m_screen_probe_field)
        {
            m_surface_cache->update_trace_records_by_proxy();
        }
    }
    // The grid fluids step before any view marches them.
    if (m_fluids != nullptr)
    {
        m_fluids->update(m_world, *encoder);
    }
    // So does the strand hair, which the passes draw from its render strands.
    if (m_hair != nullptr)
    {
        m_hair->update(m_world, *encoder);
    }
    if (m_hair_renderer != nullptr)
    {
        m_hair_renderer->update(m_world, m_hair.get());
    }
    // The particle effects take their places in the particle buffer and
    // the frame's emitter tables are uploaded before any view simulates or
    // draws them.
    m_particles->update(m_world);
    frame_context presenting{};
    bool has_presenting = false;
    std::vector<gpu::render_target> written_outputs;
    {
        PROFILE_SCOPE("views");
        for (size_t index = 0; index < m_frame_views.size(); ++index)
        {
            const view& v = m_frame_views[index];
            view_resources& resources = *find_view(v.key);
            const gpu::render_target output = v.on_swapchain() ? gpu.swapchain_target() : v.output;
            const bool clear_output = !v.capture && std::find(written_outputs.begin(), written_outputs.end(), output) ==
                                                        written_outputs.end();
            if (!v.capture)
            {
                written_outputs.push_back(output);
            }
            const size_t stages_end = v.capture ? capture_stages_end : view_stages_end;

            frame_context ctx = frame;
            ctx.primary_view = index == primary;
            begin_view(ctx, v, resources, clear_output);
            {
                PROFILE_SCOPE("passes prepare");
                m_passes.prepare_range(ctx, 0, stages_end);
            }
            {
                PROFILE_SCOPE("passes record");
                record_passes(encoder, ctx, ctx.primary_view ? &m_gpu_profiler : nullptr, 0, stages_end);
            }
            // The capture view's image becomes a face of its probe.
            if (v.capture)
            {
                m_reflection_probes->record_capture(*encoder, resources.scene_color().texture);
            }

            // Carry the view's camera state over for its next frame's
            // reprojection: the unjittered view-projection (the scene pass
            // applies the jitter on top of the camera's own matrices) and
            // the camera it came from. A no-camera frame leaves nothing to
            // reproject against.
            resources.history().end(ctx.active_camera, ctx.active_camera_handle, ctx.jitter, ctx.render_origin);
            resources.last_frame = m_frame_index;
            if (v.on_swapchain())
            {
                presenting = ctx;
                has_presenting = true;
            }
        }
    }

    // The UI and overlay stages composite over the swapchain once, with
    // the store of the last view drawn to it (the debug pass binds that
    // view's camera group for its gizmos).
    m_last_frame_presents = has_presenting && !suspended ? 1 : 0;
    // Whether the GPU profiler closed its frame early: a frame that presents
    // a generated image times the walk over that image, in the encoder the
    // views recorded into, and leaves the walk over the rendered image
    // untimed, so the frame's GPU time spans one encoder and no wait for
    // the second image.
    bool profiler_ended = false;
    m_generated_frame = {};
    if (has_presenting)
    {
        // The frame generator, from the composition every view left, with
        // the presenting view's depth and motion vectors, at the
        // composition's size.
        const color_target* generated = nullptr;
        if (generation_runs)
        {
            frame_context generation = presenting;
            generation.output_width = m_target_width;
            generation.output_height = m_target_height;
            {
                PROFILE_SCOPE("passes prepare");
                m_passes.prepare_range(generation, view_stages_end, ui_stages_begin);
            }
            {
                PROFILE_SCOPE("passes record");
                record_passes(encoder, generation, &m_gpu_profiler, view_stages_end, ui_stages_begin);
            }
            generated = presenting.resources->find(frame_resources::generated_frame);
        }

        frame_context ctx = presenting;
        ctx.current_view = nullptr;
        ctx.viewport_width = m_target_width;
        ctx.viewport_height = m_target_height;
        ctx.output_width = m_target_width;
        ctx.output_height = m_target_height;
        // A frame it generated presents the generated image first, the UI
        // composed over it in place of the composition, then the rendered
        // one.
        if (generated != nullptr && generated->target.valid())
        {
            const color_target composition = presenting.resources->get(frame_resources::composition);
            presenting.resources->publish(frame_resources::composition, *generated);
            // The tools' overlay is drawn once a frame, over the rendered
            // image: its renderers keep one set of buffers per draw in
            // flight.
            frame_context generated_ctx = ctx;
            generated_ctx.overlay = nullptr;
            {
                PROFILE_SCOPE("passes prepare");
                m_passes.prepare_range(generated_ctx, ui_stages_begin, m_passes.size());
            }
            {
                PROFILE_SCOPE("passes record");
                record_passes(encoder, generated_ctx, &m_gpu_profiler, ui_stages_begin, m_passes.size());
            }
            m_gpu_profiler.end_frame(*encoder);
            profiler_ended = true;
            {
                PROFILE_SCOPE("gpu submit");
                gpu.submit(std::move(encoder));
            }
            if (gpu.present_intermediate())
            {
                m_last_frame_presents = 2;
                m_generated_frame = generated->texture;
            }
            encoder = gpu.create_command_encoder();
            presenting.resources->publish(frame_resources::composition, composition);
        }
        {
            PROFILE_SCOPE("passes prepare");
            m_passes.prepare_range(ctx, ui_stages_begin, m_passes.size());
        }
        {
            PROFILE_SCOPE("passes record");
            record_passes(encoder, ctx, profiler_ended ? nullptr : &m_gpu_profiler, ui_stages_begin, m_passes.size());
        }
    }
    ++m_rendered_frames;
    m_presented_frames += m_last_frame_presents;
    if (!profiler_ended)
    {
        m_gpu_profiler.end_frame(*encoder);
    }
    {
        PROFILE_SCOPE("gpu submit");
        gpu.submit(std::move(encoder));
    }
    ++m_frame_index;

    // Close the frame: the device presents the swapchain image it
    // acquired for this frame.
    {
        PROFILE_SCOPE("gpu end_frame");
        gpu.end_frame();
    }
    m_in_frame = false;
}

void rendering_engine::renderer::set_frame_generator(std::unique_ptr<frame_generator> generator)
{
    assert(!m_in_frame && "renderer::set_frame_generator must not run while a frame is being recorded");
    remove_pass(builtin_passes::frame_generation);
    m_frame_generator_offered = true;
    std::string problem;
    bool placed = false;
    // Once a generator is set, the reason FSR 3 could not run no longer
    // says why none runs: a game that removes its own has none registered.
    if (generator != nullptr)
    {
        m_default_generator_problem.clear();
    }
    if (generator != nullptr && m_services.device != nullptr)
    {
        problem = generator->device_problem(*m_services.device);
        placed = add_pass(std::move(generator), pass_placement::in(render_stage::generation)) != nullptr;
    }
    const bool intermediate_present =
        m_services.device != nullptr && m_services.device->features().intermediate_present;
    frame_generation_selection selection =
        select_frame_generation(m_frame_generation_asked, placed, intermediate_present, problem);
    // Without a generator, while none was ever set, the reason FSR 3, the
    // one init would have set, could not run says more than that none is
    // registered.
    if (!placed && !selection.runs && !m_default_generator_problem.empty())
    {
        selection.fallback_reason = m_default_generator_problem;
    }
    // Each reason is warned of once, however often a generator is set.
    if (!selection.fallback_reason.empty() && selection.fallback_reason != m_frame_generation_warning)
    {
        LOG_WRN("renderer: frame generation asked for, but %s; frames are presented as rendered",
                selection.fallback_reason.c_str());
        m_frame_generation_warning = selection.fallback_reason;
    }
    else if (selection.runs && !m_frame_generation)
    {
        LOG_INF("renderer: each frame presents a generated image before its own");
    }
    // A generator that runs clears the reason last warned of, so a later
    // failure for the same reason is warned of again.
    if (selection.runs)
    {
        m_frame_generation_warning.clear();
    }
    m_frame_generation = selection.runs;
    if (placed)
    {
        set_pass_enabled(builtin_passes::frame_generation, m_frame_generation);
    }
}

void rendering_engine::renderer::collect_views()
{
    // The cameras with a render target first, then the main view (the
    // arbitration's pick among the rest), then the cameras drawing into a
    // rectangle of the swapchain.
    rendering_engine::collect_views(m_world, m_target_width, m_target_height, m_render_scale, m_frame_views);

    // A reflection probe's face due this frame renders first, so every
    // view after it sees the probe's capture as soon as its last face is in.
    if (m_reflection_probes != nullptr && m_reflection_probes->capture().has_value())
    {
        const uint32_t size = m_reflection_probes->resolution();
        view capture{};
        capture.key.capture = true;
        capture.proxy = &m_reflection_probes->capture_camera();
        capture.output_width = size;
        capture.output_height = size;
        capture.viewport = view_rect{0, 0, size, size};
        capture.render_scale = 1.0f;
        capture.capture = true;
        m_frame_views.insert(m_frame_views.begin(), capture);
    }
}

bool rendering_engine::renderer::update_views()
{
    auto& gpu = *m_services.device;

    // What the views retired last frame goes now. A view missing from
    // this frame's list goes with everything it kept, a frame later, since
    // what this frame shows of its targets (the editor's render-target
    // view) was built before the list; the device releases its GPU
    // resources once no frame uses them.
    for (const std::unique_ptr<view_resources>& resources : m_views)
    {
        resources->release_retired();
    }
    m_retired_views.clear();
    for (auto it = m_views.begin(); it != m_views.end();)
    {
        const bool listed = std::any_of(
            m_frame_views.begin(), m_frame_views.end(), [&](const view& v) { return v.key == (*it)->key(); });
        if (listed)
        {
            ++it;
            continue;
        }
        m_retired_views.push_back(std::move(*it));
        it = m_views.erase(it);
    }

    bool reallocated = false;
    for (const view& v : m_frame_views)
    {
        view_resources* resources = find_view(v.key);
        if (resources == nullptr)
        {
            m_views.push_back(std::make_unique<view_resources>(gpu, v.key));
            resources = m_views.back().get();
        }
        const uint32_t output_width = v.viewport.width;
        const uint32_t output_height = v.viewport.height;
        const uint32_t render_width = scaled_extent(output_width, v.render_scale);
        const uint32_t render_height = scaled_extent(output_height, v.render_scale);
        // A view drawing into the composition of HDR output keeps the
        // tonemap's highlights over SDR white in a float LDR target.
        const gpu::texture_format ldr_format =
            v.on_swapchain() && m_composition.target.valid() ? view_hdr_ldr_color_format : view_ldr_color_format;
        resources->resize(render_width, render_height, output_width, output_height, ldr_format);
        reallocated = resources->transients().update(
                          gpu, m_passes.graph().transients, render_width, render_height, output_width, output_height) ||
                      reallocated;
    }
    return reallocated;
}

rendering_engine::view_resources* rendering_engine::renderer::find_view(const view_key& key) const
{
    const auto found =
        std::find_if(m_views.begin(),
                     m_views.end(),
                     [&](const std::unique_ptr<view_resources>& resources) { return resources->key() == key; });
    return found != m_views.end() ? found->get() : nullptr;
}

rendering_engine::view_resources* rendering_engine::renderer::primary_view() const
{
    return find_view(m_primary_view);
}

void rendering_engine::renderer::begin_view(frame_context& ctx,
                                            const view& v,
                                            view_resources& resources,
                                            bool clear_output)
{
    auto& gpu = *m_services.device;

    ctx.current_view = &v;
    ctx.view_states = &resources.pass_states();
    ctx.active_camera_handle = v.camera;
    ctx.active_camera = v.proxy;
    // The scene's wind in the view's render space, with the zones around its
    // camera.
    const core::math::vec3 eye_position =
        v.proxy != nullptr ? core::math::vec3{v.proxy->world.m[12], v.proxy->world.m[13], v.proxy->world.m[14]}
                           : core::math::vec3{};
    ctx.wind = pack_wind_block(m_world.wind(), m_world.wind_time(), ctx.render_origin, eye_position);

    // A capture view renders the scene's radiance as it is: no temporal
    // jitter for a resolve that does not run, and no ambient occlusion or
    // screen-space reflections, whose histories and pre-pass serve the
    // views that are seen.
    if (v.capture)
    {
        ctx.post.taa.enabled = false;
        ctx.post.ambient_occlusion.enabled = false;
        ctx.post.screen_space_reflections.enabled = false;
    }

    // A camera's own ambient occlusion replaces the renderer's for its
    // view. While it is active the view's depth is laid down ahead of the
    // scene pass, which shades with the occlusion computed from it.
    if (v.proxy != nullptr && v.proxy->ambient_occlusion.has_value())
    {
        ctx.post.ambient_occlusion = *v.proxy->ambient_occlusion;
    }
    // So do ray-traced shadows, which trace from that depth.
    // The surface target is drawn while a pass asks for it, or the
    // settings do, beside the depth the pre-pass then lays down.
    ctx.surface_target = m_surface_target || m_ray_traced_reflections || m_screen_probes || m_screen_probe_field;
    ctx.depth_prepass = m_depth_prepass_enabled ||
                        (ambient_occlusion_active(ctx.post.ambient_occlusion) &&
                         m_feature_plan.runs(render_feature::screen_space_effects)) ||
                        m_ray_traced_shadows || ctx.surface_target || m_distance_field_lighting;

    // The lights the view's camera shades with: the local lights out of
    // its frustum culled, the rest held to the budget by relevance from
    // its eye. Without a camera nothing is culled.
    view_lights& lights = resources.lights();
    if (ctx.active_camera != nullptr)
    {
        const core::math::mat4 camera_world = ctx.active_camera->world;
        const float* eye = camera_world.data() + 12;
        select_view_lights(m_frame_lights,
                           &ctx.active_camera->frustum,
                           core::math::vec3{eye[0], eye[1], eye[2]},
                           m_local_light_budget,
                           lights,
                           m_frame_light_keys);
    }
    else
    {
        select_view_lights(m_frame_lights,
                           nullptr,
                           core::math::vec3{0.0f, 0.0f, 0.0f},
                           m_local_light_budget,
                           lights,
                           m_frame_light_keys);
    }
    // The view's atmosphere: the sun as its first directional light sends
    // it, then every directional light coloured by the air between the
    // camera and it.
    if (ctx.atmosphere.model != nullptr)
    {
        const float camera_z = ctx.active_camera != nullptr ? ctx.active_camera->world.data()[14]
                                                            : ctx.atmosphere.model->settings().ground_height;
        ctx.atmosphere.sun = atmosphere_sun_of(lights.directional);
        ctx.atmosphere.view_radius = atmosphere_view_radius(ctx.atmosphere.model->settings(), camera_z);
        attenuate_directional_lights(*ctx.atmosphere.model, ctx.atmosphere.view_radius, lights);
    }
    ctx.selected_lights = &lights;

    // The decals the view draws: the frame's decals culled against its
    // camera's frustum and their fade distances, held to the budget, in
    // blend order. Without a camera nothing is culled.
    view_decals& decals = m_decals->selected;
    if (ctx.active_camera != nullptr)
    {
        const float* eye = ctx.active_camera->world.data() + 12;
        select_view_decals(m_decals->frame,
                           &ctx.active_camera->frustum,
                           core::math::vec3{eye[0], eye[1], eye[2]},
                           m_decals->budget,
                           decals);
    }
    else
    {
        select_view_decals(m_decals->frame, nullptr, core::math::vec3{0.0f, 0.0f, 0.0f}, m_decals->budget, decals);
    }
    ctx.selected_decals = &decals;
    ctx.resources = &resources.resources();
    ctx.transients = &resources.transients();
    ctx.viewport_width = resources.render_width();
    ctx.viewport_height = resources.render_height();
    ctx.output_width = resources.output_width();
    ctx.output_height = resources.output_height();

    // The temporal-AA jitter is computed here from the view's render and
    // output sizes (so a resize rescales it without any pass being told),
    // in the sequence of the temporal upscaler in the list, and published
    // to every pass: the scene and skybox passes offset their projection
    // by it, the velocity pass subtracts it. Zero while the TAA pass is
    // not in the list or disabled, and for a view the upscaler does not
    // resolve at its sizes.
    ctx.jitter = core::math::vec2{0.0f, 0.0f};
    if (ctx.post.taa.enabled)
    {
        const auto* upscaler = dynamic_cast<const temporal_upscaler*>(m_passes.find(builtin_passes::taa));
        ctx.jitter =
            upscaler != nullptr
                ? upscaler->projection_jitter(
                      m_frame_index, resources.render_width(), resources.render_height(), resources.output_width())
                : taa_jitter_ndc(m_frame_index, resources.render_width(), resources.render_height());
    }
    // The view's previous unjittered view-projection is only meaningful
    // if its last frame was drawn by this same camera with no cut in
    // between.
    const view_reprojection reprojection =
        resources.history().begin(ctx.active_camera, ctx.active_camera_handle, ctx.render_origin);
    ctx.prev_jitter = reprojection.previous_jitter;
    ctx.has_prev_view_projection = reprojection.has_previous;
    ctx.prev_view_projection = reprojection.previous_view_projection;
    ctx.camera_cut = reprojection.cut;

    // The view's resources start with the renderer's own: the swapchain
    // image, the view's output, its HDR scene target with its depth and its
    // LDR target, and the grading table. The passes publish what they
    // produce on top, as they prepare.
    resource_store& store = resources.resources();
    store.clear();
    store.publish(frame_resources::swapchain, gpu.swapchain_target());
    // In HDR output the views on the swapchain draw into the composition
    // target, which holds gamma-encoded colour as a UNORM swapchain does.
    const color_target composition =
        m_composition.target.valid() ? m_composition : color_target{gpu.swapchain_target(), gpu::texture{}};
    store.publish(frame_resources::composition, composition);
    view_output output{};
    output.target = v.on_swapchain() ? composition.target : v.output;
    output.viewport = v.viewport;
    output.clear = clear_output;
    output.srgb = v.on_swapchain() ? !m_composition.target.valid() && gpu.swapchain_encodes_srgb() : true;
    output.hdr_headroom = v.on_swapchain() && m_composition.target.valid() ? m_hdr_headroom : 1.0f;
    store.publish(frame_resources::output, output);
    store.publish(frame_resources::scene_color, resources.scene_color());
    store.publish(frame_resources::scene_depth, resources.scene_depth());
    store.publish(frame_resources::ldr_color, resources.ldr_color());
    store.publish(frame_resources::reflection_probes, m_reflection_probes->data());
    if (m_global_distance_field != nullptr)
    {
        store.publish(frame_resources::global_distance_field, m_global_distance_field->data());
    }
    store.publish(frame_resources::particles, particle_data{m_particles.get()});
    if (m_surface_cache != nullptr)
    {
        store.publish(frame_resources::surface_cache, surface_cache_data{m_surface_cache.get()});
    }
    // The top level, for the ray-traced shadows, whose pass runs while it
    // is published, and with the surfaces for the ray-traced reflections.
    if (const gpu::acceleration_structure scene =
            m_ray_traced_shadows ? m_ray_tracing->top_level() : gpu::acceleration_structure{};
        scene.valid())
    {
        store.publish(frame_resources::ray_tracing_scene, scene);
    }
    if (m_ray_traced_reflections && m_ray_tracing->top_level().valid() && m_ray_tracing->surfaces().valid())
    {
        store.publish(
            frame_resources::ray_tracing_surfaces,
            ray_tracing_surface_data{m_ray_tracing->top_level(), m_ray_tracing->surfaces(), m_ray_tracing->normals()});
    }
    if (m_screen_probes && m_ray_tracing->top_level().valid() && m_ray_tracing->surfaces().valid())
    {
        store.publish(frame_resources::screen_probe_scene,
                      screen_probe_scene_data{ray_tracing_surface_data{m_ray_tracing->top_level(),
                                                                       m_ray_tracing->surfaces(),
                                                                       m_ray_tracing->normals()},
                                              m_surface_cache.get()});
    }
    if (m_screen_probe_field)
    {
        screen_probe_scene_data traced{};
        traced.cache = m_surface_cache.get();
        traced.field = true;
        store.publish(frame_resources::screen_probe_scene, traced);
    }
    if (dynamic_irradiance_runs())
    {
        store.publish(frame_resources::dynamic_irradiance,
                      dynamic_irradiance_data{m_baked_lighting.get(), m_ray_tracing.get()});
    }
    if (m_grading_lut != nullptr)
    {
        store.publish(frame_resources::grading_lut, m_grading_lut->texture);
    }
    if (m_decals->atlas.capacity() != 0)
    {
        store.publish(frame_resources::decal_atlas, m_decals->atlas.texture());
    }
    if (m_light_profiles != nullptr && m_light_profiles->texture().valid())
    {
        store.publish(frame_resources::light_profiles,
                      light_profile_data{m_light_profiles->texture(), &m_light_profiles->layers()});
    }
    if (m_fluids != nullptr && !m_fluids->frame().empty())
    {
        store.publish(frame_resources::fluids, fluid_data{&m_fluids->frame()});
    }
    if (m_hair != nullptr && !m_hair->frame().empty())
    {
        store.publish(frame_resources::hair, hair_data{&m_hair->frame()});
    }
    if (m_hair_renderer != nullptr)
    {
        store.publish(frame_resources::hair_draws, hair_draw_data{m_hair_renderer.get()});
    }
    if (m_volumes != nullptr && m_volumes->buffer().valid() && !m_volumes->drawn().empty())
    {
        store.publish(frame_resources::volumes,
                      volume_data{m_volumes->buffer(), &m_volumes->pack(), &m_volumes->drawn()});
    }
    if (m_light_functions != nullptr && m_light_functions->texture().valid())
    {
        store.publish(frame_resources::light_functions,
                      light_function_data{m_light_functions->texture(), &m_light_functions->layers()});
    }
    if (const baked_lighting_data baked =
            m_baked_lighting != nullptr ? m_baked_lighting->data() : baked_lighting_data{};
        baked.atlas.valid())
    {
        store.publish(frame_resources::baked_lighting, baked);
    }
}

void rendering_engine::renderer::record_ui_canvases(gpu::command_encoder& encoder)
{
    if (m_canvas_recorder == nullptr)
    {
        return;
    }
    const std::span<const ui_canvas> canvases = m_world.ui_canvases();
    const std::span<const ui_draw_builder::canvas_draws> drawn = m_ui_draws.canvases();
    // What each canvas was last drawn as goes with the canvas.
    std::erase_if(m_canvases_drawn,
                  [this](const drawn_canvas& entry) { return m_world.find_ui_canvas(entry.canvas) == nullptr; });
    m_canvas_recorder->begin_frame();
    for (std::size_t position = 0; position < canvases.size(); ++position)
    {
        const ui_canvas& canvas = canvases[position];
        if (canvas.target == nullptr || !canvas.enabled)
        {
            continue;
        }
        const ui_canvas_handle handle = m_world.ui_canvas_at(position);
        const auto found =
            std::find_if(drawn.begin(),
                         drawn.end(),
                         [handle](const ui_draw_builder::canvas_draws& entry) { return entry.canvas == handle; });
        const std::span<const ui_draw> draws =
            found != drawn.end() ? std::span<const ui_draw>{found->draws} : std::span<const ui_draw>{};
        const uint64_t signature = found != drawn.end() ? found->signature : 0;

        // A canvas whose elements, target and background are as they were when it was last drawn keeps its image.
        auto last = std::find_if(m_canvases_drawn.begin(),
                                 m_canvases_drawn.end(),
                                 [handle](const drawn_canvas& entry) { return entry.canvas == handle; });
        if (last != m_canvases_drawn.end() && last->signature == signature && last->target == canvas.target.get() &&
            last->background == canvas.background)
        {
            continue;
        }
        if (last == m_canvases_drawn.end())
        {
            last = m_canvases_drawn.insert(m_canvases_drawn.end(), drawn_canvas{handle});
        }
        last->signature = signature;
        last->target = canvas.target.get();
        last->background = canvas.background;

        // The render texture encodes sRGB as it stores, so the ui shader writes it linear colour.
        m_canvas_recorder->prepare(draws, canvas.target->width(), canvas.target->height(), true);
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = canvas.target->target();
        descriptor.color[0].load = gpu::load_op::clear;
        descriptor.color[0].clear_color = {
            canvas.background.x, canvas.background.y, canvas.background.z, canvas.background.w};
        descriptor.use_depth = false;
        auto pass = encoder.begin_render_pass(descriptor);
        ui_draw_recorder::record_state state = m_canvas_recorder->begin_state();
        for (std::size_t index = 0; index < draws.size(); ++index)
        {
            m_canvas_recorder->record_draw(*pass, index, state);
        }
        pass->end();
    }
    m_canvas_recorder->end_frame();
}

void rendering_engine::renderer::resolve_decals(gpu::command_encoder& encoder)
{
    if (!m_feature_plan.runs(render_feature::decals))
    {
        return;
    }
    decal_state& decals = *m_decals;
    m_world.collect_drawn_decals(decals.drawn);
    decals.frame.clear();
    decals.frame.reserve(decals.drawn.size());
    for (size_t index = 0; index < decals.drawn.size(); ++index)
    {
        frame_decal decal{};
        if (decals.atlas.resolve(*decals.drawn[index], m_frame_index, decal))
        {
            decal.order = static_cast<uint32_t>(index);
            decals.frame.push_back(decal);
        }
    }
    decals.atlas.update(encoder, m_frame_index);
}

void rendering_engine::renderer::record_passes(std::unique_ptr<gpu::command_encoder>& encoder,
                                               const frame_context& ctx,
                                               pass_hooks* hooks,
                                               size_t first,
                                               size_t last)
{
    auto& gpu = *m_services.device;

    // Where the graphics recording starts a new submission, and the async
    // value that submission waits (0 for none). The passes the frame graph
    // schedules on the async compute queue (while async compute is on) are
    // recorded first, each into an async compute encoder submitted at once,
    // so they overlap the graphics work until their join: the graphics
    // encoder is submitted right before the joining pass, and the one
    // recording from there waits for them. With split_submit the encoder is
    // also submitted where the post stage starts.
    std::vector<std::pair<size_t, uint64_t>> breaks;
    if (m_passes.async_compute())
    {
        for (const graph_async_pass& async : m_passes.graph().async_passes)
        {
            if (async.pass < first || async.pass >= last)
            {
                continue;
            }
            auto async_encoder = gpu.create_async_compute_encoder();
            m_passes.record_async(*async_encoder, ctx, async.pass);
            const uint64_t value = gpu.submit_async(std::move(async_encoder));
            if (async.join != graph_async_pass::no_join && async.join < last)
            {
                breaks.emplace_back(async.join, value);
            }
        }
    }
    const size_t post_start = m_passes.first_index_of(render_stage::post);
    if (m_split_submit && post_start > first && post_start < last)
    {
        breaks.emplace_back(post_start, 0);
    }
    std::sort(breaks.begin(), breaks.end());
    size_t from = first;
    for (size_t b = 0; b < breaks.size(); ++b)
    {
        const size_t index = breaks[b].first;
        uint64_t wait = breaks[b].second;
        // Breaks at the same pass make one submission, waiting the newest
        // value.
        while (b + 1 < breaks.size() && breaks[b + 1].first == index)
        {
            wait = std::max(wait, breaks[++b].second);
        }
        m_passes.record_range(*encoder, ctx, hooks, from, index);
        from = index;
        gpu.submit(std::move(encoder));
        if (wait != 0)
        {
            gpu.wait_async(wait);
        }
        encoder = gpu.create_command_encoder();
    }
    m_passes.record_range(*encoder, ctx, hooks, from, last);
}

void rendering_engine::renderer::update_display_output()
{
    auto& gpu = *m_services.device;
    const hdr_output_mode mode =
        m_services.graphics != nullptr ? m_services.graphics->hdr_output : hdr_output_mode::off;
    const gpu::display_capabilities capabilities = gpu.query_display_capabilities();
    gpu.request_display_encoding(requested_display_encoding(mode, capabilities));

    const bool hdr_output = mode != hdr_output_mode::off;
    // A UI element that blurs what lies behind it reads the composition back, which a swapchain image may not
    // allow (a WebGPU surface texture): the frame then composes into the composition target too, and the
    // display output pass copies it to the swapchain in SDR.
    bool backdrop = false;
    for (const ui_proxy& proxy : m_world.ui_elements())
    {
        // A world panel's element draws into its canvas, which draws no backdrop.
        backdrop =
            backdrop || (proxy.data.backdrop.has_value() && !proxy.data.groups.empty() && !proxy.data.canvas.valid());
    }
    // Frame generation reads the frame before the UI from the composition, and composes the UI over its
    // generated image in its place.
    const bool composed = hdr_output || backdrop || m_frame_generation;
    if (hdr_output != m_hdr_output)
    {
        LOG_INF("Rendering Engine: HDR output %s", hdr_output ? hdr_output_mode_name(mode) : "off");
    }
    if (composed != m_composed)
    {
        m_composed = composed;
        if (composed && m_display_output == nullptr)
        {
            auto display_output = std::make_unique<display_output_pass>(gpu);
            m_display_output = display_output.get();
            add_pass(std::move(display_output), pass_placement::in(render_stage::output));
        }
        else if (m_display_output != nullptr)
        {
            set_pass_enabled(builtin_passes::display_output, composed);
        }
        if (!hdr_output)
        {
            LOG_DBG("Rendering Engine: the frame composes off the swapchain %s",
                    !composed ? "no more" : (m_frame_generation ? "for frame generation" : "for a UI backdrop"));
        }
    }
    m_hdr_output = hdr_output;
    if (!composed)
    {
        m_hdr_headroom = 1.0f;
        m_logged_headroom = 0.0f;
        release_composition();
        return;
    }
    if (!m_composition.target.valid() || m_composition_width != m_target_width ||
        m_composition_height != m_target_height)
    {
        // A new target before the old one goes: the passes compare the
        // handle they bound against this frame's, and the device defers the
        // release until the frames that used the old one have retired.
        const color_target old = m_composition;
        gpu::render_target_descriptor descriptor{};
        descriptor.color = {{composition_format}};
        descriptor.width = std::max(m_target_width, 1u);
        descriptor.height = std::max(m_target_height, 1u);
        descriptor.with_depth = false;
        m_composition.target = gpu.create_render_target(descriptor);
        m_composition.texture = gpu.render_target_color_texture(m_composition.target);
        m_composition_width = m_target_width;
        m_composition_height = m_target_height;
        if (old.target.valid())
        {
            gpu.destroy(old.target);
        }
    }
    if (!hdr_output)
    {
        // Composed for a backdrop alone: the display output pass copies the composition in SDR.
        m_hdr_headroom = 1.0f;
        m_logged_headroom = 0.0f;
        return;
    }
    const float paper_white_setting = m_services.graphics != nullptr ? m_services.graphics->paper_white : 0.0f;
    const float paper_white = resolve_paper_white(paper_white_setting, capabilities);
    m_display_output->set_paper_white(paper_white);

    // The tonemap takes highlights over SDR white while the renderer asks
    // the device for an HDR encoding, so automatic HDR output on an SDR
    // display keeps the SDR curve; a swapchain that fell back to SDR scales
    // them down to SDR white, keeping their hue, and the composition holds
    // them all the same.
    const float peak_setting = m_services.graphics != nullptr ? m_services.graphics->hdr_peak : 0.0f;
    const float peak = resolve_hdr_peak(peak_setting, capabilities);
    const bool requests_hdr = gpu.requested_display_encoding() != gpu::display_encoding::sdr;
    m_hdr_headroom = requests_hdr ? hdr_headroom(peak, paper_white) : 1.0f;
    const gpu::display_encoding presented = gpu.active_display_encoding();
    if (presented != m_logged_encoding || m_hdr_headroom != m_logged_headroom)
    {
        LOG_INF("Rendering Engine: the display presents in %s, tonemap headroom %.3f (peak %.0f nits, paper white "
                "%.0f nits)",
                gpu::display_encoding_name(presented),
                m_hdr_headroom,
                peak,
                paper_white);
        m_logged_encoding = presented;
        m_logged_headroom = m_hdr_headroom;
    }
    if (peak != m_hdr_metadata_peak)
    {
        // The content's brightest pixel is the peak the tonemap reaches.
        gpu::hdr_metadata metadata{};
        metadata.max_luminance = peak;
        metadata.max_content_light_level = peak;
        metadata.max_frame_average_light_level = std::min(metadata.max_frame_average_light_level, peak);
        gpu.set_hdr_metadata(metadata);
        m_hdr_metadata_peak = peak;
    }
}

void rendering_engine::renderer::release_composition()
{
    if (m_composition.target.valid() && m_services.device != nullptr)
    {
        m_services.device->destroy(m_composition.target);
    }
    m_composition = color_target{};
    m_composition_width = 0;
    m_composition_height = 0;
}

void rendering_engine::renderer::on_resize(uint32_t pixel_width, uint32_t pixel_height)
{
    // The listener that calls this runs from the window's event pump,
    // never from inside render(): the targets released below may still be
    // bound to the frame being recorded otherwise.
    assert(!m_in_frame && "renderer::on_resize must not run while a frame is being recorded");

    // A zero dimension is a minimised window; the main loop skips whole
    // frames until it is restored (and the restore reports the real size),
    // so the targets keep their last usable size. A repeat of the live
    // size (the initial event, a DPI-only notification) changes nothing.
    if (pixel_width == 0 || pixel_height == 0)
    {
        return;
    }
    if (pixel_width == m_target_width && pixel_height == m_target_height)
    {
        return;
    }

    // The views on the swapchain follow the drawable: each one's targets
    // and transients are made anew at the new size at the top of the next
    // frame (new before old, so every consumer that compares the handle it
    // bound against the one its store holds sees a different handle), and
    // the device defers the release of the old ones until the last command
    // buffer that referenced them has retired.
    m_target_width = pixel_width;
    m_target_height = pixel_height;
    m_render_width = scaled_extent(pixel_width, m_render_scale);
    m_render_height = scaled_extent(pixel_height, m_render_scale);

    // Let every pass follow: the UI's pixel-space projection. The passes
    // that work per view follow each view's size from its store and keep
    // the default no-op, as do the fixed-size ones (shadow maps, debug).
    // What the views' last frames published names targets about to be
    // released, so it is dropped until the next frame publishes again.
    m_passes.resize(pixel_width, pixel_height);
    for (const std::unique_ptr<view_resources>& resources : m_views)
    {
        resources->resources().clear();
    }

    // The projection follows the drawable so the image is not stretched:
    // the world's camera owners hand the new aspect to their cameras before
    // the next frame. Both dimensions are non-zero here, so the fallback is
    // never used.
    m_world.set_drawable_aspect(drawable_aspect_ratio(pixel_width, pixel_height, 1.0f));

    LOG_INF("Rendering Engine: render targets resized to %ux%u (scene %ux%u)",
            pixel_width,
            pixel_height,
            m_render_width,
            m_render_height);
}

rendering_engine::gpu::device& rendering_engine::renderer::device() const
{
    assert(m_services.device != nullptr && "renderer::device is only valid between init and quit");
    return *m_services.device;
}

void rendering_engine::renderer::set_overlay(gpu::overlay_renderer* overlay)
{
    m_overlay = overlay;
}

std::optional<assets::reflection_capture>
rendering_engine::renderer::read_reflection_probe_capture(reflection_probe_proxy_handle probe) const
{
    if (m_reflection_probes == nullptr)
    {
        return std::nullopt;
    }
    return m_reflection_probes->read_capture(probe);
}

rendering_engine::pass* rendering_engine::renderer::add_pass(std::unique_ptr<pass> p, const pass_placement& placement)
{
    assert(!m_in_frame && "renderer::add_pass must not run while a frame is being recorded");
    pass* added = m_passes.add(std::move(p), placement);
    if (added != nullptr)
    {
        m_pass_list_changed = true;
    }
    return added;
}

bool rendering_engine::renderer::set_temporal_upscaler(std::unique_ptr<temporal_upscaler> upscaler)
{
    assert(!m_in_frame && "renderer::set_temporal_upscaler must not run while a frame is being recorded");
    if (m_target_width == 0 || m_target_height == 0 || m_services.device == nullptr)
    {
        return false;
    }
    if (upscaler == nullptr)
    {
        upscaler = std::make_unique<taa_pass>(*m_services.device, m_target_width, m_target_height);
    }
    const bool enabled = temporal_aa_active();
    remove_pass(builtin_passes::taa);
    if (add_pass(std::move(upscaler), pass_placement::after(builtin_passes::volumetric_fog)) == nullptr)
    {
        return false;
    }
    set_pass_enabled(builtin_passes::taa, enabled);
    m_post_settings.taa.enabled = temporal_aa_active();
#if defined(ALPHAENGINE_TOOLS)
    if (m_editor_grid != nullptr)
    {
        m_editor_grid->set_after_resolve(m_post_settings.taa.enabled);
    }
#endif
    return true;
}

bool rendering_engine::renderer::remove_pass(std::string_view name)
{
    assert(!m_in_frame && "renderer::remove_pass must not run while a frame is being recorded");
    // What the pass keeps for each view goes before the pass, and what it
    // published names resources it released.
    if (const pass* removed = m_passes.find(name); removed != nullptr)
    {
        for (const std::unique_ptr<view_resources>& resources : m_views)
        {
            resources->pass_states().drop(removed);
            resources->resources().clear();
        }
    }
    if (!m_passes.remove(name))
    {
        return false;
    }
    m_pass_list_changed = true;
    return true;
}

bool rendering_engine::renderer::set_pass_enabled(std::string_view name, bool enabled)
{
    assert(!m_in_frame && "renderer::set_pass_enabled must not run while a frame is being recorded");
    const bool was_enabled = m_passes.enabled(name);
    if (!m_passes.set_enabled(name, enabled))
    {
        return false;
    }
    if (was_enabled != enabled)
    {
        LOG_INF("Rendering Engine: pass '%.*s' %s",
                static_cast<int>(name.size()),
                name.data(),
                enabled ? "enabled" : "disabled");
    }
    return true;
}

bool rendering_engine::renderer::pass_enabled(std::string_view name) const
{
    return m_passes.enabled(name);
}

void rendering_engine::renderer::rebuild_pass_list()
{
    // A hazard is a pass reading a resource nothing before it produced: a
    // mis-ordered or mis-declared pass list, i.e. a programming error. It
    // stops a debug build here; a release build logs it (the list already
    // reported each offending read) and renders in the list's order.
    const bool hazard_free = m_passes.validate();
    assert(hazard_free && "pass list: a pass reads a resource before any pass produces it");
    if (!hazard_free)
    {
        LOG_ERR("Rendering Engine: the pass list has hazards; it is mis-declared or mis-ordered (see the pass_list "
                "errors above)");
    }
    m_passes.compile();

    // Per-pass GPU timings over the list, one slot per pass; disabled on
    // a device without timestamp queries. The old query sets are released
    // through the device's deferred destruction, so a frame still in
    // flight keeps writing its own.
    gpu::device& device = *m_services.device;
    m_gpu_profiler.shutdown(device);
    m_gpu_profiler.init(device, m_passes.pass_names());
    m_pass_list_changed = false;
}

bool rendering_engine::renderer::temporal_aa_active() const
{
    return m_passes.enabled(builtin_passes::taa);
}

rendering_engine::basic_material& rendering_engine::renderer::get_basic_material()
{
    return m_materials.get_basic_material();
}

rendering_engine::instanced_material& rendering_engine::renderer::get_instanced_material()
{
    return m_materials.get_instanced_material();
}

rendering_engine::phong_material& rendering_engine::renderer::get_phong_material()
{
    return m_materials.get_phong_material();
}

rendering_engine::standard_material& rendering_engine::renderer::get_standard_material()
{
    return m_materials.get_standard_material();
}

rendering_engine::point_cloud_material& rendering_engine::renderer::get_point_cloud_material()
{
    return m_materials.get_point_cloud_material();
}

rendering_engine::line_material& rendering_engine::renderer::get_line_material()
{
    return m_materials.get_line_material();
}

rendering_engine::line_material& rendering_engine::renderer::get_debug_line_material()
{
    return m_materials.get_debug_line_material();
}

rendering_engine::debug_draw::infinite_grid* rendering_engine::renderer::editor_grid() noexcept
{
#if defined(ALPHAENGINE_TOOLS)
    return m_editor_grid.get();
#else
    return nullptr;
#endif
}

rendering_engine::grid_material& rendering_engine::renderer::get_grid_material()
{
    return m_materials.get_grid_material();
}

std::unique_ptr<rendering_engine::grid_material> rendering_engine::renderer::create_grid_material(float fade_distance)
{
    return m_materials.create_grid_material(fade_distance);
}

rendering_engine::ui_material& rendering_engine::renderer::get_ui_material()
{
    return m_materials.get_ui_material();
}

rendering_engine::ui_material& rendering_engine::renderer::get_ui_text_material()
{
    return m_materials.get_ui_text_material();
}

void rendering_engine::renderer::set_post_settings(const post_settings& settings)
{
    m_post_settings = settings;

    // Temporal AA runs while its pass does: switching it switches the pass,
    // which also starts or stops the projection jitter and the velocity
    // pass's work from the next frame. A degenerate drawable registers no
    // TAA pass, so the stored value reports what really runs.
    set_pass_enabled(builtin_passes::taa, settings.taa.enabled);
    m_post_settings.taa.enabled = temporal_aa_active();
#if defined(ALPHAENGINE_TOOLS)
    // The grid draws after the resolve while temporal AA runs, through the
    // scene pass otherwise (see infinite_grid::set_after_resolve).
    if (m_editor_grid != nullptr)
    {
        m_editor_grid->set_after_resolve(m_post_settings.taa.enabled);
    }
#endif
}

const rendering_engine::post_settings& rendering_engine::renderer::get_post_settings() const
{
    return m_post_settings;
}

bool rendering_engine::renderer::grading_lut_loaded() const
{
    return m_grading_lut != nullptr && m_grading_lut_path == m_post_settings.grading.lut;
}

void rendering_engine::renderer::update_grading_lut()
{
    const std::string& path = m_post_settings.grading.lut;
    if (path == m_grading_lut_path)
    {
        return;
    }
    // Remember the path before trying it, so a table that fails is
    // reported once rather than every frame until the path changes.
    m_grading_lut_path = path;
    m_grading_lut.reset();
    if (path.empty())
    {
        LOG_INF("Colour grading: off");
        return;
    }

    if (m_services.assets == nullptr)
    {
        LOG_WRN("Colour grading: no asset cache to load '%s' through; grading stays off", path.c_str());
        return;
    }

    // Linear, not sRGB: the texels are already the encoded output colours
    // the lookup must return unchanged.
    std::shared_ptr<texture_asset> lut;
    try
    {
        lut = m_services.assets->load_texture(core::os::utf8_path(path), assets::color_space::linear);
    }
    catch (const std::exception& error)
    {
        LOG_WRN("Colour grading: could not load LUT '%s' (%s); grading stays off", path.c_str(), error.what());
        return;
    }

    // An N^2 x N strip: N slices of N x N side by side. Anything else would
    // be looked up with the wrong slice size.
    const uint64_t size = lut->height;
    if (size < 2 || static_cast<uint64_t>(lut->width) != size * size)
    {
        LOG_WRN("Colour grading: '%s' is %ux%u, not an N*N x N strip LUT; grading stays off",
                path.c_str(),
                lut->width,
                lut->height);
        return;
    }
    m_grading_lut = std::move(lut);
    LOG_INF("Colour grading: using '%s' (%ux%ux%u)",
            path.c_str(),
            static_cast<unsigned int>(size),
            static_cast<unsigned int>(size),
            static_cast<unsigned int>(size));
}

void rendering_engine::renderer::set_depth_prepass(bool enabled)
{
    if (enabled != m_depth_prepass_enabled)
    {
        LOG_INF("Rendering Engine: depth pre-pass %s", enabled ? "enabled" : "disabled");
    }
    m_depth_prepass_enabled = enabled;
}

bool rendering_engine::renderer::ray_traced_shadows_active() const noexcept
{
    return m_ray_traced_shadows;
}

bool rendering_engine::renderer::ray_traced_reflections_active() const noexcept
{
    return m_ray_traced_reflections;
}

const rendering_engine::surface_cache* rendering_engine::renderer::surface_cache() const noexcept
{
    return m_surface_cache.get();
}

const rendering_engine::global_distance_field_volume* rendering_engine::renderer::global_distance_field() const noexcept
{
    return m_global_distance_field.get();
}

bool rendering_engine::renderer::dynamic_gi_active() const noexcept
{
    return m_dynamic_gi;
}

bool rendering_engine::renderer::dynamic_irradiance_runs() const noexcept
{
    return m_dynamic_gi && m_ray_tracing != nullptr && m_baked_lighting != nullptr &&
           !m_baked_lighting->dynamic_volumes().empty();
}

bool rendering_engine::renderer::depth_prepass_enabled() const
{
    return m_depth_prepass_enabled;
}

const rendering_engine::render_stats& rendering_engine::renderer::get_render_stats() const
{
    return m_render_stats;
}

const rendering_engine::particle_stats& rendering_engine::renderer::get_particle_stats() const
{
    static const particle_stats none{};
    return m_particles != nullptr ? m_particles->stats() : none;
}

const rendering_engine::gpu_profiler& rendering_engine::renderer::get_gpu_profiler() const
{
    return m_gpu_profiler;
}

uint32_t rendering_engine::renderer::target_width() const
{
    return m_target_width;
}

uint32_t rendering_engine::renderer::target_height() const
{
    return m_target_height;
}

uint32_t rendering_engine::renderer::ldr_color_width() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->output_width() : 0;
}

uint32_t rendering_engine::renderer::ldr_color_height() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->output_height() : 0;
}

uint32_t rendering_engine::renderer::render_width() const
{
    return m_render_width;
}

uint32_t rendering_engine::renderer::render_height() const
{
    return m_render_height;
}

std::vector<std::string> rendering_engine::renderer::pass_names() const
{
    return m_passes.pass_names();
}

rendering_engine::gpu::texture rendering_engine::renderer::scene_color_texture() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->scene_color().texture : gpu::texture{};
}

rendering_engine::gpu::texture rendering_engine::renderer::scene_depth_texture() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->scene_depth() : gpu::texture{};
}

rendering_engine::gpu::texture rendering_engine::renderer::ldr_color_texture() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->ldr_color().texture : gpu::texture{};
}

rendering_engine::gpu::texture rendering_engine::renderer::composition_texture() const
{
    return m_composition.texture;
}

uint32_t rendering_engine::renderer::composition_width() const
{
    return m_composition.target.valid() ? m_composition_width : 0;
}

uint32_t rendering_engine::renderer::composition_height() const
{
    return m_composition.target.valid() ? m_composition_height : 0;
}

rendering_engine::gpu::texture_format rendering_engine::renderer::ldr_color_format() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->ldr_format() : view_ldr_color_format;
}

const rendering_engine::transient_pool& rendering_engine::renderer::transients() const noexcept
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->transients() : m_no_transients;
}

const rendering_engine::compiled_graph& rendering_engine::renderer::frame_graph() const noexcept
{
    return m_passes.graph();
}

std::string rendering_engine::renderer::frame_graph_dump() const
{
    std::vector<transient_placement> placements;
    const transient_pool& pool = transients();
    placements.reserve(pool.entries().size());
    for (const transient_pool::entry& e : pool.entries())
    {
        placements.push_back({e.name, e.width, e.height, e.heap, e.offset, e.size});
    }
    return format_frame_graph(m_passes.graph(), m_passes.pass_names(), placements);
}

rendering_engine::gpu::texture rendering_engine::renderer::velocity_texture() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->resources().get(frame_resources::velocity) : gpu::texture{};
}

rendering_engine::gpu::texture rendering_engine::renderer::directional_shadow_map() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->resources().get(frame_resources::directional_shadow).map : gpu::texture{};
}

rendering_engine::gpu::texture rendering_engine::renderer::shadow_atlas() const
{
    const view_resources* view = primary_view();
    return view != nullptr ? view->resources().get(frame_resources::local_shadows).atlas : gpu::texture{};
}

rendering_engine::gpu::texture rendering_engine::renderer::environment_brdf_lut() const
{
    return m_world.environment_brdf_lut();
}

std::unique_ptr<rendering_engine::standard_material> rendering_engine::renderer::create_standard_material()
{
    return m_materials.create_standard_material(m_world.environment());
}

const std::shared_ptr<rendering_engine::material_template>&
rendering_engine::renderer::get_standard_material_template() const
{
    return m_materials.get_standard_material_template();
}

void rendering_engine::renderer::set_environment(const environment_probe* env)
{
    m_user_environment = env;
    apply_environment();
}

void rendering_engine::renderer::apply_environment()
{
    // The skybox pass follows the world's environment from its next
    // prepare; mirror the choice onto every live standard material, so all
    // their surfaces pick up the matching image-based ambient.
    const environment_probe* env =
        m_atmosphere_environment != nullptr ? m_atmosphere_environment.get() : m_user_environment;
    m_world.set_environment(env);
    m_materials.set_environment(env);
}

void rendering_engine::renderer::set_atmosphere(const atmosphere_settings& atmosphere)
{
    m_world.set_atmosphere(atmosphere);
}

void rendering_engine::renderer::set_clouds(const cloud_settings& clouds)
{
    m_world.set_clouds(clouds);
}

void rendering_engine::renderer::update_atmosphere()
{
    const atmosphere_settings& settings = m_world.atmosphere();
    if (!settings.enabled)
    {
        if (m_atmosphere != nullptr || m_atmosphere_environment != nullptr)
        {
            // Hand the world and the materials back the environment set
            // before the probe they bind goes.
            std::unique_ptr<environment_probe> retired = std::move(m_atmosphere_environment);
            apply_environment();
            m_atmosphere.reset();
        }
        return;
    }

    if (m_atmosphere == nullptr || !(m_atmosphere_settings == settings))
    {
        PROFILE_SCOPE("atmosphere model");
        m_atmosphere = std::make_unique<atmosphere_model>(settings, m_services.jobs);
        m_atmosphere_settings = settings;
        ++m_atmosphere_revision;
    }

    // The environment follows the scene's sun, the first enabled
    // directional light, as the views' selections take it.
    m_world.collect_enabled_lights(m_frame_lights, m_frame_light_keys);
    const atmosphere_sun sun = atmosphere_sun_of(m_frame_lights);
    const atmosphere_sun& built = m_atmosphere_environment_sun;
    const float cos_moved = core::math::dot(sun.direction, built.direction);
    const float illuminance = core::math::length(sun.illuminance);
    const float built_illuminance = core::math::length(built.illuminance);
    const bool moved = cos_moved < std::cos(m_atmosphere->settings().environment_update_angle);
    const bool brightened = std::abs(illuminance - built_illuminance) > 0.02f * std::max(built_illuminance, 1e-4f);
    if (m_atmosphere_environment != nullptr && m_atmosphere_environment_revision == m_atmosphere_revision && !moved &&
        !brightened && sun.present == built.present)
    {
        return;
    }

    PROFILE_SCOPE("atmosphere environment");
    const atmosphere_settings& model_settings = m_atmosphere->settings();
    const uint32_t face_size = std::clamp(model_settings.environment_size, 8u, 256u);
    const float ground_radius = atmosphere_view_radius(model_settings, model_settings.ground_height);
    auto& gpu = *m_services.device;
    auto environment = std::make_unique<environment_probe>(
        gpu,
        face_size,
        m_atmosphere->environment_faces(ground_radius, sun.direction, sun.illuminance, face_size, m_services.jobs));
    // The world and the materials move to the new probe before the old one
    // goes; the device releases its textures once no frame uses them.
    std::unique_ptr<environment_probe> retired = std::move(m_atmosphere_environment);
    m_atmosphere_environment = std::move(environment);
    m_atmosphere_environment_sun = sun;
    m_atmosphere_environment_revision = m_atmosphere_revision;
    apply_environment();
}

void rendering_engine::renderer::set_fog(const fog_settings& fog)
{
    m_world.set_fog(fog);
}
