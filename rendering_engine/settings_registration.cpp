// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/settings_registration.hpp>

#include <cctype>
#include <optional>
#include <string>
#include <string_view>

#include <core/log.hpp>
#include <core/settings_parse.hpp>
#include <core/settings_registry.hpp>
#include <rendering_engine/camera/camera_settings.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/lighting/dynamic_irradiance.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/post_settings.hpp>
#include <rendering_engine/resources/streaming_settings.hpp>
#include <rendering_engine/resources/virtual_texturing_settings.hpp>
#include <rendering_engine/ui/ui_settings.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr unsigned int k_max_parallel_draw_threshold = 1u << 20;
        constexpr float k_min_field_of_view = 1.0f;
        constexpr float k_max_field_of_view = 179.0f;
        constexpr unsigned int k_min_shadow_resolution = 256;
        constexpr unsigned int k_max_shadow_resolution = 8192;
        constexpr float k_min_shadow_distance = 1.0f;
        constexpr float k_max_shadow_distance = 10000.0f;
        constexpr float k_max_shadow_bias = 0.1f;
        constexpr float k_max_shadow_slope_bias = 16.0f;
        constexpr unsigned int k_min_shadow_atlas_size = 512;
        constexpr unsigned int k_max_shadow_atlas_size = 16384;
        constexpr float k_min_virtual_first_extent = 0.25f;
        constexpr unsigned int k_max_virtual_page_budget = 4096;
        constexpr float k_max_virtual_bias = 16.0f;
        constexpr unsigned int k_min_shadow_tile_size = 32;

        constexpr float k_max_exposure = 64.0f;
        constexpr float k_max_bloom_threshold = 64.0f;
        constexpr float k_max_bloom_strength = 8.0f;
        constexpr float k_max_taa_feedback = 0.99f;
        constexpr float k_max_volumetric_fog_density_scale = 64.0f;
        constexpr float k_max_volumetric_fog_anisotropy = 0.99f;
        constexpr float k_max_volumetric_fog_distance = 10000.0f;
        constexpr unsigned int k_max_volumetric_fog_steps = 128;
        constexpr float k_max_volumetric_fog_intensity = 64.0f;
        constexpr float k_max_ambient_occlusion_radius = 100.0f;
        constexpr float k_max_ambient_occlusion_intensity = 8.0f;
        constexpr float k_max_screen_space_reflection_distance = 1000.0f;
        constexpr float k_max_screen_space_reflection_thickness = 100.0f;
        constexpr unsigned int k_max_screen_space_reflection_steps = 512;
        constexpr float k_min_depth_of_field_max_radius = depth_of_field_settings::min_max_radius;
        constexpr float k_max_depth_of_field_max_radius = depth_of_field_settings::max_max_radius;
        constexpr float k_max_motion_blur_intensity = 2.0f;
        constexpr unsigned int k_min_motion_blur_samples = 2;
        constexpr unsigned int k_max_motion_blur_samples = 32;
        constexpr float k_min_motion_blur_radius = 1.0f;
        constexpr float k_max_motion_blur_radius = 256.0f;
        constexpr float k_min_exposure_ev = -16.0f;
        constexpr float k_max_exposure_ev = 32.0f;
        constexpr float k_max_exposure_speed = 100.0f;
        constexpr float k_max_exposure_compensation = 16.0f;
        constexpr float k_max_lens_flare_threshold = lens_flare_settings::max_threshold;
        constexpr unsigned int k_max_lens_flare_ghosts = lens_flare_settings::max_ghost_count;
        constexpr float k_max_lens_flare_halo_radius = lens_flare_settings::max_halo_radius;
        constexpr float k_max_lens_flare_halo_strength = lens_flare_settings::max_halo_strength;
        constexpr float k_max_lens_flare_dispersion = lens_flare_settings::max_dispersion;
        constexpr unsigned int k_min_chromatic_aberration_samples = chromatic_aberration_settings::min_samples;
        constexpr unsigned int k_max_chromatic_aberration_samples = chromatic_aberration_settings::max_samples;
        constexpr float k_min_vignette_smoothness = vignette_settings::min_smoothness;
        constexpr float k_max_film_grain_size = film_grain_settings::max_size;
        constexpr float k_min_sharpen_radius = sharpen_settings::min_radius;
        constexpr float k_max_sharpen_radius = sharpen_settings::max_radius;

        std::optional<graphics_backend> parse_graphics_backend(std::string_view text)
        {
            text = core::trim(text);
            for (const graphics_backend backend : {graphics_backend::vulkan,
                                                   graphics_backend::d3d12,
                                                   graphics_backend::metal,
                                                   graphics_backend::webgpu,
                                                   graphics_backend::null})
            {
                if (core::equals_ignoring_case(text, graphics_backend_name(backend)))
                {
                    return backend;
                }
            }
            return std::nullopt;
        }

        std::optional<hdr_output_mode> parse_hdr_output_mode(std::string_view text)
        {
            text = core::trim(text);
            for (const hdr_output_mode mode :
                 {hdr_output_mode::off, hdr_output_mode::automatic, hdr_output_mode::hdr10, hdr_output_mode::scrgb})
            {
                if (core::equals_ignoring_case(text, hdr_output_mode_name(mode)))
                {
                    return mode;
                }
            }
            return std::nullopt;
        }

        std::optional<global_illumination_mode> parse_global_illumination_mode(std::string_view text)
        {
            text = core::trim(text);
            for (const global_illumination_mode mode :
                 {global_illumination_mode::baked, global_illumination_mode::dynamic})
            {
                if (core::equals_ignoring_case(text, global_illumination_mode_name(mode)))
                {
                    return mode;
                }
            }
            return std::nullopt;
        }

        std::optional<d3d12_adapter> parse_d3d12_adapter(std::string_view text)
        {
            text = core::trim(text);
            for (const d3d12_adapter adapter : {d3d12_adapter::hardware, d3d12_adapter::warp})
            {
                if (core::equals_ignoring_case(text, d3d12_adapter_name(adapter)))
                {
                    return adapter;
                }
            }
            return std::nullopt;
        }

        std::optional<webgpu_limits> parse_webgpu_limits(std::string_view text)
        {
            text = core::trim(text);
            for (const webgpu_limits limits : {webgpu_limits::adapter, webgpu_limits::desktop, webgpu_limits::core})
            {
                if (core::equals_ignoring_case(text, webgpu_limits_name(limits)))
                {
                    return limits;
                }
            }
            return std::nullopt;
        }

        std::optional<gpu::debug_layer_mode> parse_debug_layer_mode(std::string_view text)
        {
            text = core::trim(text);
            for (const gpu::debug_layer_mode mode : {gpu::debug_layer_mode::automatic,
                                                     gpu::debug_layer_mode::off,
                                                     gpu::debug_layer_mode::on,
                                                     gpu::debug_layer_mode::gpu_validation})
            {
                if (core::equals_ignoring_case(text, debug_layer_mode_name(mode)))
                {
                    return mode;
                }
            }
            return std::nullopt;
        }

        std::optional<path_tracer_traversal_mode> parse_path_tracer_traversal(std::string_view text)
        {
            for (const path_tracer_traversal_mode traversal : {path_tracer_traversal_mode::automatic,
                                                               path_tracer_traversal_mode::software,
                                                               path_tracer_traversal_mode::hardware})
            {
                if (core::equals_ignoring_case(text, path_tracer_traversal_name(traversal)))
                {
                    return traversal;
                }
            }
            return std::nullopt;
        }

        std::optional<async_compute_mode> parse_async_compute_mode(std::string_view text)
        {
            text = core::trim(text);
            for (const async_compute_mode mode :
                 {async_compute_mode::automatic, async_compute_mode::on, async_compute_mode::off})
            {
                if (core::equals_ignoring_case(text, async_compute_mode_name(mode)))
                {
                    return mode;
                }
            }
            return std::nullopt;
        }

        std::optional<upscaler_kind> parse_upscaler_kind(std::string_view text)
        {
            text = core::trim(text);
            for (const upscaler_kind upscaler : {upscaler_kind::taa, upscaler_kind::fsr2})
            {
                if (core::equals_ignoring_case(text, upscaler_kind_name(upscaler)))
                {
                    return upscaler;
                }
            }
            return std::nullopt;
        }

        std::optional<frame_generator_kind> parse_frame_generator_kind(std::string_view text)
        {
            text = core::trim(text);
            for (const frame_generator_kind generator : {frame_generator_kind::automatic, frame_generator_kind::copy})
            {
                if (core::equals_ignoring_case(text, frame_generator_kind_name(generator)))
                {
                    return generator;
                }
            }
            return std::nullopt;
        }

        std::optional<upscaler_quality_mode> parse_upscaler_quality_mode(std::string_view text)
        {
            text = core::trim(text);
            for (const upscaler_quality_mode quality : {upscaler_quality_mode::native,
                                                        upscaler_quality_mode::quality,
                                                        upscaler_quality_mode::balanced,
                                                        upscaler_quality_mode::performance,
                                                        upscaler_quality_mode::ultra_performance})
            {
                if (core::equals_ignoring_case(text, upscaler_quality_mode_name(quality)))
                {
                    return quality;
                }
            }
            return std::nullopt;
        }

        std::optional<tonemap_curve> parse_tonemap_curve(std::string_view text)
        {
            text = core::trim(text);
            constexpr tonemap_curve k_all_curves[] = {
                tonemap_curve::none, tonemap_curve::reinhard, tonemap_curve::aces};
            for (const tonemap_curve curve : k_all_curves)
            {
                if (core::equals_ignoring_case(text, tonemap_curve_name(curve)))
                {
                    return curve;
                }
            }
            return std::nullopt;
        }

        std::optional<ambient_occlusion_level> parse_ambient_occlusion_level(std::string_view text)
        {
            text = core::trim(text);
            for (const ambient_occlusion_level level :
                 {ambient_occlusion_level::low, ambient_occlusion_level::medium, ambient_occlusion_level::high})
            {
                if (core::equals_ignoring_case(text, ambient_occlusion_level_name(level)))
                {
                    return level;
                }
            }
            return std::nullopt;
        }

        std::optional<depth_of_field_level> parse_depth_of_field_level(std::string_view text)
        {
            text = core::trim(text);
            for (const depth_of_field_level level :
                 {depth_of_field_level::low, depth_of_field_level::medium, depth_of_field_level::high})
            {
                if (core::equals_ignoring_case(text, depth_of_field_level_name(level)))
                {
                    return level;
                }
            }
            return std::nullopt;
        }

        std::optional<subsurface_scattering_level> parse_subsurface_scattering_level(std::string_view text)
        {
            text = core::trim(text);
            for (const subsurface_scattering_level level : {subsurface_scattering_level::low,
                                                            subsurface_scattering_level::medium,
                                                            subsurface_scattering_level::high})
            {
                if (core::equals_ignoring_case(text, subsurface_scattering_level_name(level)))
                {
                    return level;
                }
            }
            return std::nullopt;
        }

        // ALPHAENGINE_<KEY>: the field's environment variable, derived from its `post` key.
        std::string post_env_name(std::string_view key)
        {
            std::string name{"ALPHAENGINE_"};
            for (const char c : key)
            {
                name.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
            }
            return name;
        }

        // --<key> with dashes for underscores: the field's command-line option.
        std::string post_cli_flag(std::string_view key)
        {
            std::string name{"--"};
            for (const char c : key)
            {
                name.push_back(c == '_' ? '-' : c);
            }
            return name;
        }

        // Every post field is exposed on the environment and the command line under names mechanically
        // derived from its JSON key (see post_env_name / post_cli_flag); this applies that shared surface on
        // top of whichever add_* call registered the field itself.
        core::settings_field&
        with_post_surface(core::settings_field& field, std::string_view key, std::string help_line)
        {
            return field.with_env(post_env_name(key)).with_cli(post_cli_flag(key)).with_help(std::move(help_line));
        }
    } // namespace

    void register_settings(core::settings_registry& registry,
                           graphics_settings& graphics,
                           camera_settings& camera,
                           shadow_settings& shadows)
    {
        core::typed_section<graphics_settings> graphics_section =
            core::add_typed_section(registry, "graphics", graphics);
        graphics_section
            .add_choice(
                "backend",
                [](std::string_view s) { return parse_graphics_backend(s).has_value(); },
                [](graphics_settings& s, std::string_view text) { s.backend = *parse_graphics_backend(text); },
                [](const graphics_settings& s) -> std::string { return graphics_backend_name(s.backend); },
                "a supported graphics backend (vulkan, d3d12, metal, webgpu, null)")
            .with_env("ALPHAENGINE_GRAPHICS_BACKEND")
            .with_cli("--backend")
            .with_help("  --backend <name>         gpu backend: vulkan, d3d12 on windows, metal on macos\n"
                       "                           (the default there), webgpu (a build with it), or\n"
                       "                           null: headless, no window, gpu or audio (a dedicated\n"
                       "                           server)\n");
        graphics_section
            .add_choice(
                "d3d12_adapter",
                [](std::string_view s) { return parse_d3d12_adapter(s).has_value(); },
                [](graphics_settings& s, std::string_view text) { s.adapter = *parse_d3d12_adapter(text); },
                [](const graphics_settings& s) -> std::string { return d3d12_adapter_name(s.adapter); },
                "hardware or warp")
            .with_env("ALPHAENGINE_D3D12_ADAPTER")
            .with_cli("--d3d12-adapter")
            .with_help("  --d3d12-adapter <a>      d3d12 adapter: hardware, or warp (software)\n");
        graphics_section
            .add_choice(
                "webgpu_limits",
                [](std::string_view s) { return parse_webgpu_limits(s).has_value(); },
                [](graphics_settings& s, std::string_view text)
                { s.webgpu_device_limits = *parse_webgpu_limits(text); },
                [](const graphics_settings& s) -> std::string { return webgpu_limits_name(s.webgpu_device_limits); },
                "adapter, desktop or core")
            .with_env("ALPHAENGINE_WEBGPU_LIMITS")
            .with_cli("--webgpu-limits")
            .with_help("  --webgpu-limits <l>      webgpu device: adapter (its limits and features), desktop\n"
                       "                           (the desktop tier's limits), or core (webgpu's default\n"
                       "                           limits, no optional feature)\n");
        graphics_section.add_flag("reduced_lit_path", &graphics_settings::reduced_lit_path)
            .with_env("ALPHAENGINE_REDUCED_LIT_PATH")
            .with_cli("--reduced-lit-path")
            .with_help("  --reduced-lit-path <on|off>\n"
                       "                           run on a device below the full lit path's limits, without the\n"
                       "                           features it leaves out (off by default: refuse to start)\n");
        graphics_section
            .add_choice(
                "d3d12_debug_layer",
                [](std::string_view s) { return parse_debug_layer_mode(s).has_value(); },
                [](graphics_settings& s, std::string_view text) { s.debug_layer = *parse_debug_layer_mode(text); },
                [](const graphics_settings& s) -> std::string { return debug_layer_mode_name(s.debug_layer); },
                "auto, off, on or gpu")
            .with_env("ALPHAENGINE_D3D12_DEBUG_LAYER")
            .with_cli("--d3d12-debug-layer")
            .with_help("  --d3d12-debug-layer <m>  d3d12 debug layer: auto (debug builds), off, on, or gpu\n"
                       "                           (with gpu-based validation)\n");
        graphics_section.add_flag("temporal_aa", &graphics_settings::temporal_aa).with_env("ALPHAENGINE_TAA");
        graphics_section
            .add_choice(
                "hdr_output",
                [](std::string_view s) { return parse_hdr_output_mode(s).has_value(); },
                [](graphics_settings& s, std::string_view text) { s.hdr_output = *parse_hdr_output_mode(text); },
                [](const graphics_settings& s) -> std::string { return hdr_output_mode_name(s.hdr_output); },
                "off, auto, hdr10 or scrgb")
            .with_env("ALPHAENGINE_HDR_OUTPUT")
            .with_cli("--hdr-output")
            .with_help("  --hdr-output <mode>      display output: off (sdr), auto (hdr while the display's hdr\n"
                       "                           mode is on), hdr10 or scrgb\n");
        graphics_section
            .add_number("paper_white", &graphics_settings::paper_white, 0.0f, graphics_settings::max_paper_white)
            .with_env("ALPHAENGINE_PAPER_WHITE")
            .with_cli("--paper-white")
            .with_help("  --paper-white <nits>     sdr white in hdr output, the ui's brightness; 0 takes the\n"
                       "                           display's sdr white level, else 200\n");
        graphics_section.add_number("hdr_peak", &graphics_settings::hdr_peak, 0.0f, graphics_settings::max_hdr_peak)
            .with_env("ALPHAENGINE_HDR_PEAK")
            .with_cli("--hdr-peak")
            .with_help("  --hdr-peak <nits>        the brightest highlight in hdr output; 0 takes the display's\n"
                       "                           peak luminance, else 1000\n");
        graphics_section
            .add_choice(
                "upscaler",
                [](std::string_view s) { return parse_upscaler_kind(s).has_value(); },
                [](graphics_settings& s, std::string_view text) { s.upscaler = *parse_upscaler_kind(text); },
                [](const graphics_settings& s) -> std::string { return upscaler_kind_name(s.upscaler); },
                "taa or fsr2")
            .with_env("ALPHAENGINE_UPSCALER")
            .with_cli("--upscaler")
            .with_help("  --upscaler <name>        temporal upscaler: taa, or fsr2 (temporal aa where the device\n"
                       "                           lacks what it needs)\n");
        graphics_section
            .add_choice(
                "upscaler_quality",
                [](std::string_view s) { return parse_upscaler_quality_mode(s).has_value(); },
                [](graphics_settings& s, std::string_view text)
                { s.upscaler_quality = *parse_upscaler_quality_mode(text); },
                [](const graphics_settings& s) -> std::string
                { return upscaler_quality_mode_name(s.upscaler_quality); },
                "native, quality, balanced, performance or ultra_performance")
            .with_env("ALPHAENGINE_UPSCALER_QUALITY")
            .with_cli("--upscaler-quality")
            .with_help("  --upscaler-quality <q>   render scale preset: native, quality (0.67), balanced (0.59),\n"
                       "                           performance (0.5) or ultra_performance (0.33)\n");
        // 0 is the default, no value: the scene follows upscaler_quality's
        // preset (see graphics_settings::render_scale).
        graphics_section
            .add_number("render_scale", &graphics_settings::render_scale, 0.0f, graphics_settings::max_render_scale)
            .with_env("ALPHAENGINE_RENDER_SCALE")
            .with_cli("--render-scale")
            .with_help("  --render-scale <s>       scene resolution as a fraction of the output, 0.25 to 1;\n"
                       "                           0 follows --upscaler-quality\n");
        graphics_section.add_flag("depth_prepass", &graphics_settings::depth_prepass)
            .with_env("ALPHAENGINE_DEPTH_PREPASS");
        graphics_section.add_flag("gpu_culling", &graphics_settings::gpu_culling).with_env("ALPHAENGINE_GPU_CULLING");
        graphics_section.add_flag("cluster_culling", &graphics_settings::cluster_culling)
            .with_env("ALPHAENGINE_CLUSTER_CULLING");
        graphics_section.add_flag("mesh_shaders", &graphics_settings::mesh_shaders)
            .with_env("ALPHAENGINE_MESH_SHADERS");
        graphics_section.add_flag("ground_grid", &graphics_settings::ground_grid)
            .with_env("ALPHAENGINE_GROUND_GRID")
            .with_cli("--ground-grid", core::settings_cli_style::presence)
            .with_help("  --ground-grid            draw the ground grid from the first frame (tools builds)\n");
        graphics_section.add_flag("ray_traced_shadows", &graphics_settings::ray_traced_shadows)
            .with_env("ALPHAENGINE_RAY_TRACED_SHADOWS")
            .with_cli("--ray-traced-shadows", core::settings_cli_style::presence)
            .with_help("  --ray-traced-shadows     ray trace the sun's shadow where the device has ray queries\n");
        graphics_section.add_flag("ray_traced_reflections", &graphics_settings::ray_traced_reflections)
            .with_env("ALPHAENGINE_RAY_TRACED_REFLECTIONS")
            .with_cli("--ray-traced-reflections", core::settings_cli_style::presence)
            .with_help("  --ray-traced-reflections ray trace the reflections where the device has ray queries\n");
        graphics_section.add_flag("distance_fields", &graphics_settings::distance_fields)
            .with_env("ALPHAENGINE_DISTANCE_FIELDS")
            .with_cli("--distance-fields", core::settings_cli_style::presence)
            .with_help("  --distance-fields        keep a global distance field around the camera\n");
        graphics_section
            .add_count("distance_field_bricks",
                       &graphics_settings::distance_field_bricks,
                       graphics_settings::min_distance_field_bricks,
                       graphics_settings::max_distance_field_bricks)
            .with_env("ALPHAENGINE_DISTANCE_FIELD_BRICKS")
            .with_cli("--distance-field-bricks")
            .with_help("  --distance-field-bricks <n>\n"
                       "                           bricks the distance field atlas holds\n");
        graphics_section.add_flag("distance_field_debug", &graphics_settings::distance_field_debug)
            .with_env("ALPHAENGINE_DISTANCE_FIELD_DEBUG")
            .with_cli("--distance-field-debug", core::settings_cli_style::presence)
            .with_help("  --distance-field-debug   draw the global distance field over the image (tools builds)\n");
        graphics_section.add_flag("surface_cache_debug", &graphics_settings::surface_cache_debug)
            .with_env("ALPHAENGINE_SURFACE_CACHE_DEBUG")
            .with_cli("--surface-cache-debug", core::settings_cli_style::presence)
            .with_help("  --surface-cache-debug    draw the surface cache's radiance over a corner of the image\n"
                       "                           (tools builds)\n");
        graphics_section.add_flag("distance_field_ao", &graphics_settings::distance_field_ao)
            .with_env("ALPHAENGINE_DISTANCE_FIELD_AO")
            .with_cli("--distance-field-ao", core::settings_cli_style::presence)
            .with_help("  --distance-field-ao      trace ambient occlusion through the global distance field\n");
        graphics_section.add_flag("distance_field_shadows", &graphics_settings::distance_field_shadows)
            .with_env("ALPHAENGINE_DISTANCE_FIELD_SHADOWS")
            .with_cli("--distance-field-shadows", core::settings_cli_style::presence)
            .with_help("  --distance-field-shadows soft sun shadows from the global distance field past the\n"
                       "                           shadow maps\n");
        graphics_section.add_flag("variable_rate_shading", &graphics_settings::variable_rate_shading)
            .with_env("ALPHAENGINE_VARIABLE_RATE_SHADING")
            .with_cli("--variable-rate-shading", core::settings_cli_style::presence)
            .with_help("  --variable-rate-shading  shade flat, dark and moving parts of the scene at a coarser rate\n"
                       "                           where the device reads a shading rate image\n");
        graphics_section.add_flag("variable_rate_shading_overlay", &graphics_settings::variable_rate_shading_overlay)
            .with_env("ALPHAENGINE_VARIABLE_RATE_SHADING_OVERLAY")
            .with_cli("--variable-rate-shading-overlay", core::settings_cli_style::presence)
            .with_help("  --variable-rate-shading-overlay\n"
                       "                           tint the picture by its shading rates (tools builds)\n");
        graphics_section.add_flag("surface_target", &graphics_settings::surface_target)
            .with_env("ALPHAENGINE_SURFACE_TARGET")
            .with_cli("--surface-target", core::settings_cli_style::presence)
            .with_help("  --surface-target         draw the depth pre-pass's surface target on every view\n");
        graphics_section.add_flag("dynamic_gi", &graphics_settings::dynamic_gi)
            .with_env("ALPHAENGINE_DYNAMIC_GI")
            .with_cli("--dynamic-gi")
            .with_help("  --dynamic-gi <on|off>    update the dynamic irradiance volumes' probes where the device\n"
                       "                           has ray queries (on by default)\n");
        graphics_section
            .add_count("dynamic_gi_probe_budget",
                       &graphics_settings::dynamic_gi_probe_budget,
                       1,
                       max_dynamic_irradiance_budget)
            .with_env("ALPHAENGINE_DYNAMIC_GI_PROBE_BUDGET")
            .with_cli("--dynamic-gi-probe-budget")
            .with_help("  --dynamic-gi-probe-budget <n>\n"
                       "                           most dynamic irradiance probes updated a frame\n");
        graphics_section
            .add_choice(
                "global_illumination",
                [](std::string_view s) { return parse_global_illumination_mode(s).has_value(); },
                [](graphics_settings& s, std::string_view text)
                { s.global_illumination = *parse_global_illumination_mode(text); },
                [](const graphics_settings& s) -> std::string
                { return global_illumination_mode_name(s.global_illumination); },
                "baked or dynamic")
            .with_env("ALPHAENGINE_GLOBAL_ILLUMINATION")
            .with_cli("--global-illumination")
            .with_help("  --global-illumination <m> diffuse indirect light: baked (lightmaps and volumes) or\n"
                       "                           dynamic (screen probes traced into the surface cache)\n");
        graphics_section
            .add_count("surface_cache_resolution",
                       &graphics_settings::surface_cache_resolution,
                       graphics_settings::min_surface_cache_resolution,
                       graphics_settings::max_surface_cache_resolution)
            .with_env("ALPHAENGINE_SURFACE_CACHE_RESOLUTION")
            .with_cli("--surface-cache-resolution")
            .with_help("  --surface-cache-resolution <n>\n"
                       "                           edge of the surface cache's atlas in texels\n");
        graphics_section
            .add_count("surface_cache_capture_budget",
                       &graphics_settings::surface_cache_capture_budget,
                       1,
                       graphics_settings::max_surface_cache_capture_budget)
            .with_env("ALPHAENGINE_SURFACE_CACHE_CAPTURE_BUDGET")
            .with_cli("--surface-cache-capture-budget")
            .with_help("  --surface-cache-capture-budget <n>\n"
                       "                           most surface cards captured a frame\n");
        graphics_section
            .add_count("surface_cache_lighting_budget",
                       &graphics_settings::surface_cache_lighting_budget,
                       1,
                       graphics_settings::max_surface_cache_lighting_budget)
            .with_env("ALPHAENGINE_SURFACE_CACHE_LIGHTING_BUDGET")
            .with_cli("--surface-cache-lighting-budget")
            .with_help("  --surface-cache-lighting-budget <n>\n"
                       "                           most surface cards lit again a frame\n");
        graphics_section
            .add_count("path_tracer", &graphics_settings::path_tracer, 0, graphics_settings::max_path_tracer_samples)
            .with_env("ALPHAENGINE_PATH_TRACE")
            .with_cli("--path-trace")
            .with_help("  --path-trace <samples>   path trace the view to this many samples a pixel (0: off)\n");
        graphics_section
            .add_choice(
                "path_tracer_traversal",
                [](std::string_view s) { return parse_path_tracer_traversal(s).has_value(); },
                [](graphics_settings& s, std::string_view text)
                { s.path_tracer_traversal = *parse_path_tracer_traversal(text); },
                [](const graphics_settings& s) -> std::string
                { return path_tracer_traversal_name(s.path_tracer_traversal); },
                "auto, software or hardware")
            .with_env("ALPHAENGINE_PATH_TRACE_TRAVERSAL")
            .with_cli("--path-trace-traversal")
            .with_help("  --path-trace-traversal <how>\n"
                       "                           the path tracer's rays: auto, software or hardware\n");
        graphics_section.add_flag("path_tracer_map_array", &graphics_settings::path_tracer_map_array)
            .with_env("ALPHAENGINE_PATH_TRACE_MAP_ARRAY")
            .with_cli("--path-trace-map-array", core::settings_cli_style::presence)
            .with_help("  --path-trace-map-array   the path tracer reads its maps from a texture array even where\n"
                       "                           the device has bindless textures\n");
        graphics_section.add_flag("screen_probes_distance_field", &graphics_settings::screen_probes_distance_field)
            .with_env("ALPHAENGINE_SCREEN_PROBES_DISTANCE_FIELD")
            .with_cli("--screen-probes-distance-field", core::settings_cli_style::presence)
            .with_help("  --screen-probes-distance-field\n"
                       "                           trace the screen probes through the global distance field\n"
                       "                           even where the device has ray queries\n");
        graphics_section.add_count("anisotropy", &graphics_settings::anisotropy, 1, graphics_settings::max_anisotropy)
            .with_env("ALPHAENGINE_ANISOTROPY")
            .with_cli("--anisotropy")
            .with_help("  --anisotropy <n>         anisotropic filtering of surface textures, 1 (off) to 16\n");
        graphics_section
            .add_count(
                "frames_in_flight", &graphics_settings::frames_in_flight, 1, graphics_settings::max_frames_in_flight)
            .with_env("ALPHAENGINE_FRAMES_IN_FLIGHT")
            .with_cli("--frames-in-flight")
            .with_help("  --frames-in-flight <n>   frames the vulkan backend keeps in flight, 1 to 2\n");
        graphics_section
            .add_count("headless_frame_rate",
                       &graphics_settings::headless_frame_rate,
                       0,
                       graphics_settings::max_headless_frame_rate)
            .with_env("ALPHAENGINE_HEADLESS_FRAME_RATE")
            .with_cli("--headless-frame-rate")
            .with_help("  --headless-frame-rate <n> frames a second with --backend null, 0 unpaced\n");
        graphics_section
            .add_count("parallel_draw_threshold",
                       &graphics_settings::parallel_draw_threshold,
                       0,
                       k_max_parallel_draw_threshold)
            .with_env("ALPHAENGINE_PARALLEL_DRAW_THRESHOLD")
            .with_cli("--parallel-draw-threshold")
            .with_help("  --parallel-draw-threshold <n>\n"
                       "                           draws above which the scene pass records in parallel\n"
                       "                           on vulkan (and per recording chunk); 0 disables\n");
        graphics_section
            .add_count("local_light_budget",
                       &graphics_settings::local_light_budget,
                       1,
                       graphics_settings::max_local_light_budget)
            .with_env("ALPHAENGINE_LOCAL_LIGHT_BUDGET")
            .with_cli("--local-light-budget")
            .with_help("  --local-light-budget <n>  most point and spot lights a view shades with\n");
        graphics_section
            .add_count("reflection_probe_resolution",
                       &graphics_settings::reflection_probe_resolution,
                       graphics_settings::min_reflection_probe_resolution,
                       graphics_settings::max_reflection_probe_resolution)
            .with_env("ALPHAENGINE_REFLECTION_PROBE_RESOLUTION")
            .with_cli("--reflection-probe-resolution")
            .with_help("  --reflection-probe-resolution <n>\n"
                       "                           texels across a reflection probe's capture\n");
        graphics_section
            .add_count("reflection_probe_budget",
                       &graphics_settings::reflection_probe_budget,
                       1,
                       graphics_settings::max_reflection_probe_budget)
            .with_env("ALPHAENGINE_REFLECTION_PROBE_BUDGET")
            .with_cli("--reflection-probe-budget")
            .with_help("  --reflection-probe-budget <n>  most reflection probes captured and blended\n");
        graphics_section
            .add_count("decal_budget", &graphics_settings::decal_budget, 1, graphics_settings::max_decal_budget)
            .with_env("ALPHAENGINE_DECAL_BUDGET")
            .with_cli("--decal-budget")
            .with_help("  --decal-budget <n>       most decals a view draws\n");
        graphics_section
            .add_count("particle_budget",
                       &graphics_settings::particle_budget,
                       graphics_settings::min_particle_budget,
                       graphics_settings::max_particle_budget)
            .with_env("ALPHAENGINE_PARTICLE_BUDGET")
            .with_cli("--particle-budget")
            .with_help("  --particle-budget <n>    particles every playing effect shares\n");
        graphics_section
            .add_count("decal_atlas_size",
                       &graphics_settings::decal_atlas_size,
                       graphics_settings::min_decal_atlas_size,
                       graphics_settings::max_decal_atlas_size)
            .with_env("ALPHAENGINE_DECAL_ATLAS_SIZE")
            .with_cli("--decal-atlas-size")
            .with_help("  --decal-atlas-size <n>   texels across a layer of the decal atlas, 64 to 2048\n");
        graphics_section
            .add_count("lightmap_page_size",
                       &graphics_settings::lightmap_page_size,
                       graphics_settings::min_lightmap_page_size,
                       graphics_settings::max_lightmap_page_size)
            .with_env("ALPHAENGINE_LIGHTMAP_PAGE_SIZE")
            .with_cli("--lightmap-page-size")
            .with_help("  --lightmap-page-size <n> texels across a page of the lightmap array, 64 to 4096\n");
        graphics_section
            .add_count("lightmap_pages", &graphics_settings::lightmap_pages, 1, graphics_settings::max_lightmap_pages)
            .with_env("ALPHAENGINE_LIGHTMAP_PAGES")
            .with_cli("--lightmap-pages")
            .with_help("  --lightmap-pages <n>     most lightmaps drawn at once\n");
        graphics_section
            .add_number(
                "lod_error_pixels", &graphics_settings::lod_error_pixels, 0.0f, graphics_settings::max_lod_error_pixels)
            .with_env("ALPHAENGINE_LOD_ERROR_PIXELS")
            .with_cli("--lod-error-pixels")
            .with_help("  --lod-error-pixels <p>   most error a mesh's level of detail may show, in pixels;\n"
                       "                           0 always draws the full level\n");
        graphics_section.add_flag("split_submit", &graphics_settings::split_submit)
            .with_env("ALPHAENGINE_SPLIT_SUBMIT")
            .with_cli("--split-submit", core::settings_cli_style::presence)
            .with_help("  --split-submit           submit each frame as two command buffers\n");
        graphics_section.add_flag("frame_generation", &graphics_settings::frame_generation)
            .with_env("ALPHAENGINE_FRAME_GENERATION")
            .with_cli("--frame-generation", core::settings_cli_style::presence)
            .with_help("  --frame-generation       present a generated image before each rendered one\n");
        graphics_section
            .add_choice(
                "frame_generator",
                [](std::string_view s) { return parse_frame_generator_kind(s).has_value(); },
                [](graphics_settings& s, std::string_view text)
                { s.frame_generator = *parse_frame_generator_kind(text); },
                [](const graphics_settings& s) -> std::string { return frame_generator_kind_name(s.frame_generator); },
                "auto or copy")
            .with_env("ALPHAENGINE_FRAME_GENERATOR")
            .with_cli("--frame-generator")
            .with_help("  --frame-generator <name> the frame generator: auto, or copy (the rendered image again, for\n"
                       "                           tests and smoke runs)\n");
        graphics_section
            .add_choice(
                "async_compute",
                [](std::string_view s) { return parse_async_compute_mode(s).has_value(); },
                [](graphics_settings& s, std::string_view text) { s.async_compute = *parse_async_compute_mode(text); },
                [](const graphics_settings& s) -> std::string { return async_compute_mode_name(s.async_compute); },
                "auto, on or off")
            .with_env("ALPHAENGINE_ASYNC_COMPUTE")
            .with_cli("--async-compute")
            .with_help("  --async-compute <mode>   async compute queue use: auto, on (also on the graphics\n"
                       "                           queue) or off\n");
        graphics_section.set_log_resolved(
            [](const graphics_settings& s)
            {
                LOG_INF(
                    "Graphics settings resolved: backend=%s d3d12_adapter=%s d3d12_debug_layer=%s temporal_aa=%s "
                    "upscaler=%s upscaler_quality=%s render_scale=%.3f depth_prepass=%s "
                    "gpu_culling=%s cluster_culling=%s mesh_shaders=%s anisotropy=%u frames_in_flight=%u "
                    "parallel_draw_threshold=%u local_light_budget=%u lod_error_pixels=%.2f split_submit=%s "
                    "async_compute=%s "
                    "reflection_probe_resolution=%u reflection_probe_budget=%u decal_budget=%u decal_atlas_size=%u "
                    "particle_budget=%u lightmap_page_size=%u lightmap_pages=%u hdr_output=%s paper_white=%.0f "
                    "hdr_peak=%.0f ray_traced_shadows=%s ray_traced_reflections=%s distance_fields=%s dynamic_gi=%s "
                    "dynamic_gi_probe_budget=%u variable_rate_shading=%s",
                    graphics_backend_name(s.backend),
                    d3d12_adapter_name(s.adapter),
                    debug_layer_mode_name(s.debug_layer),
                    core::on_off(s.temporal_aa),
                    upscaler_kind_name(s.upscaler),
                    upscaler_quality_mode_name(s.upscaler_quality),
                    static_cast<double>(s.render_scale),
                    core::on_off(s.depth_prepass),
                    core::on_off(s.gpu_culling),
                    core::on_off(s.cluster_culling),
                    core::on_off(s.mesh_shaders),
                    s.anisotropy,
                    s.frames_in_flight,
                    s.parallel_draw_threshold,
                    s.local_light_budget,
                    static_cast<double>(s.lod_error_pixels),
                    core::on_off(s.split_submit),
                    async_compute_mode_name(s.async_compute),
                    s.reflection_probe_resolution,
                    s.reflection_probe_budget,
                    s.decal_budget,
                    s.decal_atlas_size,
                    s.particle_budget,
                    s.lightmap_page_size,
                    s.lightmap_pages,
                    hdr_output_mode_name(s.hdr_output),
                    static_cast<double>(s.paper_white),
                    static_cast<double>(s.hdr_peak),
                    core::on_off(s.ray_traced_shadows),
                    core::on_off(s.ray_traced_reflections),
                    core::on_off(s.distance_fields),
                    core::on_off(s.dynamic_gi),
                    s.dynamic_gi_probe_budget,
                    core::on_off(s.variable_rate_shading));
            });

        core::typed_section<camera_settings> camera_section = core::add_typed_section(registry, "camera", camera);
        camera_section.add_number(
            "fov_degrees", &camera_settings::field_of_view, k_min_field_of_view, k_max_field_of_view);
        camera_section.set_log_resolved(
            [](const camera_settings& s)
            { LOG_INF("Camera settings resolved: fov=%.1f", static_cast<double>(s.field_of_view)); });

        core::typed_section<shadow_settings> shadows_section = core::add_typed_section(registry, "shadows", shadows);
        shadows_section
            .add_count("resolution", &shadow_settings::resolution, k_min_shadow_resolution, k_max_shadow_resolution)
            .with_env("ALPHAENGINE_SHADOW_RESOLUTION")
            .with_cli("--shadow-resolution")
            .with_help("  --shadow-resolution <n>  texels per side of the directional shadow cascades\n");
        shadows_section.add_number("distance", &shadow_settings::distance, k_min_shadow_distance, k_max_shadow_distance)
            .with_env("ALPHAENGINE_SHADOW_DISTANCE")
            .with_cli("--shadow-distance")
            .with_help("  --shadow-distance <d>    view depth the directional cascades cover\n");
        shadows_section
            .add_count("cascade_count", &shadow_settings::cascade_count, 1, shadow_settings::max_cascade_count)
            .with_env("ALPHAENGINE_SHADOW_CASCADES")
            .with_cli("--shadow-cascades")
            .with_help("  --shadow-cascades <n>    directional shadow cascades, 1 to 4\n");
        shadows_section.add_number("bias", &shadow_settings::bias, 0.0f, k_max_shadow_bias)
            .with_env("ALPHAENGINE_SHADOW_BIAS")
            .with_cli("--shadow-bias")
            .with_help("  --shadow-bias <b>        directional receiver depth bias\n");
        shadows_section.add_number("slope_bias", &shadow_settings::slope_bias, 0.0f, k_max_shadow_slope_bias)
            .with_env("ALPHAENGINE_SHADOW_SLOPE_BIAS")
            .with_cli("--shadow-slope-bias")
            .with_help("  --shadow-slope-bias <s>  rasterizer slope bias of the shadow passes\n");
        shadows_section.add_count("pcf_kernel", &shadow_settings::pcf_kernel, 1, shadow_settings::max_pcf_kernel)
            .with_env("ALPHAENGINE_SHADOW_PCF_KERNEL")
            .with_cli("--shadow-pcf-kernel")
            .with_help("  --shadow-pcf-kernel <n>  hardware pcf taps per side, 1 to 8\n");
        shadows_section
            .add_count("atlas_size", &shadow_settings::atlas_size, k_min_shadow_atlas_size, k_max_shadow_atlas_size)
            .with_env("ALPHAENGINE_SHADOW_ATLAS_SIZE")
            .with_cli("--shadow-atlas-size")
            .with_help("  --shadow-atlas-size <n>  texels per side of the point and spot shadow atlas\n");
        shadows_section
            .add_count(
                "spot_tile_size", &shadow_settings::spot_tile_size, k_min_shadow_tile_size, k_max_shadow_atlas_size)
            .with_env("ALPHAENGINE_SHADOW_SPOT_TILE_SIZE")
            .with_cli("--shadow-spot-tile-size")
            .with_help("  --shadow-spot-tile-size <n>  atlas tile edge of the most relevant spot light\n");
        shadows_section
            .add_count(
                "point_tile_size", &shadow_settings::point_tile_size, k_min_shadow_tile_size, k_max_shadow_atlas_size)
            .with_env("ALPHAENGINE_SHADOW_POINT_TILE_SIZE")
            .with_cli("--shadow-point-tile-size")
            .with_help("  --shadow-point-tile-size <n> atlas cube-face tile edge of the most relevant point light\n");
        shadows_section
            .add_count(
                "min_tile_size", &shadow_settings::min_tile_size, k_min_shadow_tile_size, k_max_shadow_atlas_size)
            .with_env("ALPHAENGINE_SHADOW_MIN_TILE_SIZE")
            .with_cli("--shadow-min-tile-size")
            .with_help("  --shadow-min-tile-size <n>   smallest atlas tile a shadowed light gets\n");
        shadows_section
            .add_count("max_shadowed_spot_lights",
                       &shadow_settings::max_shadowed_spot_lights,
                       0,
                       shadow_settings::max_spot_shadow_count)
            .with_env("ALPHAENGINE_SHADOWED_SPOT_LIGHTS")
            .with_cli("--shadowed-spot-lights")
            .with_help("  --shadowed-spot-lights <n>   spot lights a view shadows, 0 to 8\n");
        shadows_section
            .add_count("max_shadowed_point_lights",
                       &shadow_settings::max_shadowed_point_lights,
                       0,
                       shadow_settings::max_point_shadow_count)
            .with_env("ALPHAENGINE_SHADOWED_POINT_LIGHTS")
            .with_cli("--shadowed-point-lights")
            .with_help("  --shadowed-point-lights <n>  point lights a view shadows, 0 to 4\n");
        shadows_section
            .add_count("max_shadowed_area_lights",
                       &shadow_settings::max_shadowed_area_lights,
                       0,
                       shadow_settings::max_area_shadow_count)
            .with_env("ALPHAENGINE_SHADOWED_AREA_LIGHTS")
            .with_cli("--shadowed-area-lights")
            .with_help("  --shadowed-area-lights <n>   area lights a view shadows, 0 to 2\n");
        shadows_section.add_flag("area_penumbra", &shadow_settings::area_penumbra)
            .with_env("ALPHAENGINE_SHADOW_AREA_PENUMBRA");
        shadows_section.add_flag("cache_static_tiles", &shadow_settings::cache_static_tiles)
            .with_env("ALPHAENGINE_SHADOW_CACHE");
        shadows_section.add_flag("virtual_shadow_maps", &shadow_settings::virtual_shadow_maps)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_MAPS")
            .with_cli("--virtual-shadow-maps", core::settings_cli_style::presence)
            .with_help("  --virtual-shadow-maps    shadow the sun through the virtual shadow map, not the cascades\n");
        shadows_section
            .add_count("virtual_levels", &shadow_settings::virtual_levels, 1, shadow_settings::max_virtual_levels)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_LEVELS");
        shadows_section
            .add_number("virtual_first_extent",
                        &shadow_settings::virtual_first_extent,
                        k_min_virtual_first_extent,
                        k_max_shadow_distance)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_FIRST_EXTENT");
        shadows_section
            .add_number("virtual_depth_range",
                        &shadow_settings::virtual_depth_range,
                        k_min_shadow_distance,
                        k_max_shadow_distance)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_DEPTH_RANGE");
        shadows_section
            .add_count("virtual_pool_size",
                       &shadow_settings::virtual_pool_size,
                       k_min_shadow_atlas_size,
                       k_max_shadow_atlas_size)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_POOL_SIZE");
        shadows_section
            .add_count("virtual_page_budget", &shadow_settings::virtual_page_budget, 1, k_max_virtual_page_budget)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_PAGE_BUDGET");
        shadows_section.add_number("virtual_bias", &shadow_settings::virtual_bias, 0.0f, k_max_virtual_bias)
            .with_env("ALPHAENGINE_VIRTUAL_SHADOW_BIAS");
        shadows_section.set_log_resolved(
            [](const shadow_settings& s)
            {
                LOG_INF(
                    "Shadow settings: resolution=%u distance=%.1f cascades=%u bias=%.5f slope_bias=%.2f pcf_kernel=%u "
                    "atlas=%u spot_tile=%u point_tile=%u min_tile=%u spots=%u points=%u areas=%u area_penumbra=%s "
                    "virtual=%s levels=%u first_extent=%.2f depth_range=%.1f pool=%u page_budget=%u virtual_bias=%.2f",
                    s.resolution,
                    static_cast<double>(s.distance),
                    s.cascade_count,
                    static_cast<double>(s.bias),
                    static_cast<double>(s.slope_bias),
                    s.pcf_kernel,
                    s.atlas_size,
                    s.spot_tile_size,
                    s.point_tile_size,
                    s.min_tile_size,
                    s.max_shadowed_spot_lights,
                    s.max_shadowed_point_lights,
                    s.max_shadowed_area_lights,
                    s.area_penumbra ? "on" : "off",
                    core::on_off(s.virtual_shadow_maps),
                    s.virtual_levels,
                    static_cast<double>(s.virtual_first_extent),
                    static_cast<double>(s.virtual_depth_range),
                    s.virtual_pool_size,
                    s.virtual_page_budget,
                    static_cast<double>(s.virtual_bias));
            });
    }

    void register_virtual_texturing_settings(core::settings_registry& registry, virtual_texturing_settings& settings)
    {
        using vt = virtual_texturing_settings;
        core::typed_section<vt> section = core::add_typed_section(registry, "virtual_texturing", settings);
        section.add_flag("enabled", &vt::enabled)
            .with_env("ALPHAENGINE_VIRTUAL_TEXTURING")
            .with_cli("--virtual-texturing")
            .with_help("  --virtual-texturing <on|off>\n"
                       "                           stream virtual textures' pages where they are seen\n");
        section.add_count("atlas_pages", &vt::atlas_pages, 2, vt::max_atlas_pages)
            .with_env("ALPHAENGINE_VIRTUAL_TEXTURE_PAGES")
            .with_cli("--virtual-texture-pages")
            .with_help("  --virtual-texture-pages <n>\n"
                       "                           pages across the virtual textures' page atlas\n");
        section.add_count("feedback_divisor", &vt::feedback_divisor, 1, vt::max_feedback_divisor);
        section.add_count("uploads_per_frame", &vt::uploads_per_frame, 1, vt::max_uploads_per_frame);
        section.add_count("max_pending_reads", &vt::max_pending_reads, 1, vt::max_max_pending_reads);
        section.set_log_resolved(
            [](const vt& s)
            {
                LOG_INF("Virtual texturing settings resolved: enabled=%s atlas_pages=%u feedback_divisor=%u "
                        "uploads_per_frame=%u max_pending_reads=%u",
                        core::on_off(s.enabled),
                        s.atlas_pages,
                        s.feedback_divisor,
                        s.uploads_per_frame,
                        s.max_pending_reads);
            });
    }

    void register_ui_settings(core::settings_registry& registry, ui_settings& ui)
    {
        core::typed_section<ui_settings> section = core::add_typed_section(registry, "ui", ui);
        section.add_number("scale", &ui_settings::scale, ui_settings::min_scale, ui_settings::max_scale)
            .with_env("ALPHAENGINE_UI_SCALE")
            .with_cli("--ui-scale")
            .with_help("  --ui-scale <s>           UI documents drawn s times the display's scale\n");
        section.add_number("safe_area_margin", &ui_settings::safe_area_margin, 0.0f, ui_settings::max_safe_area_margin)
            .with_env("ALPHAENGINE_UI_SAFE_AREA_MARGIN")
            .with_cli("--ui-safe-area-margin")
            .with_help("  --ui-safe-area-margin <points>\n"
                       "                           how far safe-area UI keeps inside the display's safe area\n");
        section.set_log_resolved(
            [](const ui_settings& s)
            {
                LOG_INF("UI settings resolved: scale=%g safe_area_margin=%g",
                        static_cast<double>(s.scale),
                        static_cast<double>(s.safe_area_margin));
            });
    }

    void register_streaming_settings(core::settings_registry& registry, streaming_settings& streaming)
    {
        core::typed_section<streaming_settings> section = core::add_typed_section(registry, "streaming", streaming);
        section.add_flag("enabled", &streaming_settings::enabled)
            .with_env("ALPHAENGINE_TEXTURE_STREAMING")
            .with_cli("--texture-streaming")
            .with_help("  --texture-streaming <on|off>\n"
                       "                           stream the mips of cooked textures by screen size\n");
        section
            .add_count("texture_budget_mb",
                       &streaming_settings::texture_budget_mb,
                       1,
                       streaming_settings::max_texture_budget_mb)
            .with_env("ALPHAENGINE_TEXTURE_BUDGET")
            .with_cli("--texture-budget")
            .with_help("  --texture-budget <MiB>   texture memory the streamed textures may hold\n");
        section.add_count("floor_size", &streaming_settings::floor_size, 1, streaming_settings::max_floor_size)
            .with_env("ALPHAENGINE_TEXTURE_STREAMING_FLOOR");
        section
            .add_count("upload_kb_per_frame",
                       &streaming_settings::upload_kb_per_frame,
                       64,
                       streaming_settings::max_upload_kb_per_frame)
            .with_env("ALPHAENGINE_TEXTURE_UPLOAD_KB");
        section.add_count(
            "max_pending_reads", &streaming_settings::max_pending_reads, 1, streaming_settings::max_max_pending_reads);
        section.add_flag("clusters", &streaming_settings::clusters)
            .with_env("ALPHAENGINE_CLUSTER_STREAMING")
            .with_cli("--cluster-streaming")
            .with_help("  --cluster-streaming <on|off>\n"
                       "                           stream the cluster pages of virtualized geometry\n");
        section
            .add_count("cluster_budget_mb",
                       &streaming_settings::cluster_budget_mb,
                       1,
                       streaming_settings::max_cluster_budget_mb)
            .with_env("ALPHAENGINE_CLUSTER_BUDGET")
            .with_cli("--cluster-budget")
            .with_help("  --cluster-budget <MiB>   memory the streamed meshes' cluster pages may hold\n");
        section.set_log_resolved(
            [](const streaming_settings& s)
            {
                LOG_INF("Streaming settings resolved: enabled=%s texture_budget_mb=%u floor_size=%u "
                        "upload_kb_per_frame=%u max_pending_reads=%u clusters=%s cluster_budget_mb=%u",
                        core::on_off(s.enabled),
                        s.texture_budget_mb,
                        s.floor_size,
                        s.upload_kb_per_frame,
                        s.max_pending_reads,
                        core::on_off(s.clusters),
                        s.cluster_budget_mb);
            });
    }

    void register_post_settings(core::settings_registry& registry, post_process_settings& post)
    {
        core::typed_section<post_process_settings> section = core::add_typed_section(registry, "post", post);

        with_post_surface(section.add_number("exposure", &post_process_settings::exposure, 0.0f, k_max_exposure),
                          "exposure",
                          "  --exposure <e>                        manual exposure scale\n");
        with_post_surface(
            section.add_choice(
                "tonemap",
                [](std::string_view s) { return parse_tonemap_curve(s).has_value(); },
                [](post_process_settings& s, std::string_view text) { s.tonemap = *parse_tonemap_curve(text); },
                [](const post_process_settings& s) -> std::string { return tonemap_curve_name(s.tonemap); },
                "one of none|reinhard|aces"),
            "tonemap",
            "  --tonemap <curve>                     tonemap curve: none, reinhard or aces\n");
        with_post_surface(section.add_flag("bloom", &post_process_settings::bloom),
                          "bloom",
                          "  --bloom <on|off>                      hdr bloom glow\n");
        with_post_surface(
            section.add_number("bloom_threshold", &post_process_settings::bloom_threshold, 0.0f, k_max_bloom_threshold),
            "bloom_threshold",
            "  --bloom-threshold <t>                 luminance above which pixels bloom\n");
        with_post_surface(section.add_number("bloom_knee", &post_process_settings::bloom_knee, 0.0f, 1.0f),
                          "bloom_knee",
                          "  --bloom-knee <k>                      bloom soft knee, 0 to 1\n");
        with_post_surface(
            section.add_number("bloom_strength", &post_process_settings::bloom_strength, 0.0f, k_max_bloom_strength),
            "bloom_strength",
            "  --bloom-strength <s>                  bloom glow strength\n");
        with_post_surface(
            section.add_number("taa_feedback", &post_process_settings::taa_feedback, 0.0f, k_max_taa_feedback),
            "taa_feedback",
            "  --taa-feedback <f>                    temporal-aa history weight, 0 to 0.99\n");
        with_post_surface(section.add_flag("fxaa", &post_process_settings::fxaa),
                          "fxaa",
                          "  --fxaa <on|off>                       fast approximate anti-aliasing\n");
        with_post_surface(section.add_flag("ambient_occlusion", &post_process_settings::ambient_occlusion),
                          "ambient_occlusion",
                          "  --ambient-occlusion <on|off>          ground-truth ambient occlusion\n");
        with_post_surface(section.add_number("ambient_occlusion_radius",
                                             &post_process_settings::ambient_occlusion_radius,
                                             0.0f,
                                             k_max_ambient_occlusion_radius),
                          "ambient_occlusion_radius",
                          "  --ambient-occlusion-radius <r>        world-space occlusion radius\n");
        with_post_surface(section.add_number("ambient_occlusion_intensity",
                                             &post_process_settings::ambient_occlusion_intensity,
                                             0.0f,
                                             k_max_ambient_occlusion_intensity),
                          "ambient_occlusion_intensity",
                          "  --ambient-occlusion-intensity <p>     exponent on the visibility, 1 physical\n");
        with_post_surface(section.add_choice(
                              "ambient_occlusion_quality",
                              [](std::string_view s) { return parse_ambient_occlusion_level(s).has_value(); },
                              [](post_process_settings& s, std::string_view text)
                              { s.ambient_occlusion_quality = *parse_ambient_occlusion_level(text); },
                              [](const post_process_settings& s) -> std::string
                              { return ambient_occlusion_level_name(s.ambient_occlusion_quality); },
                              "one of low|medium|high"),
                          "ambient_occlusion_quality",
                          "  --ambient-occlusion-quality <q>       ambient occlusion quality: low, medium or high\n");
        with_post_surface(
            section.add_flag("screen_space_reflections", &post_process_settings::screen_space_reflections),
            "screen_space_reflections",
            "  --screen-space-reflections <on|off>   reflections traced through the previous frame\n");
        with_post_surface(section.add_number("screen_space_reflection_max_distance",
                                             &post_process_settings::screen_space_reflection_max_distance,
                                             0.0f,
                                             k_max_screen_space_reflection_distance),
                          "screen_space_reflection_max_distance",
                          "  --screen-space-reflection-max-distance <d>  world-space length of a traced reflection\n");
        with_post_surface(section.add_number("screen_space_reflection_thickness",
                                             &post_process_settings::screen_space_reflection_thickness,
                                             0.0f,
                                             k_max_screen_space_reflection_thickness),
                          "screen_space_reflection_thickness",
                          "  --screen-space-reflection-thickness <t>  world-space thickness of every surface\n");
        with_post_surface(section.add_number("screen_space_reflection_max_roughness",
                                             &post_process_settings::screen_space_reflection_max_roughness,
                                             0.0f,
                                             1.0f),
                          "screen_space_reflection_max_roughness",
                          "  --screen-space-reflection-max-roughness <r>  roughness from which nothing is traced\n");
        with_post_surface(section.add_count("screen_space_reflection_steps",
                                            &post_process_settings::screen_space_reflection_steps,
                                            1,
                                            k_max_screen_space_reflection_steps),
                          "screen_space_reflection_steps",
                          "  --screen-space-reflection-steps <n>   most trace steps, 1 to 512\n");
        with_post_surface(section.add_flag("volumetric_fog", &post_process_settings::volumetric_fog),
                          "volumetric_fog",
                          "  --volumetric-fog <on|off>             raymarched height fog\n");
        with_post_surface(section.add_number("volumetric_fog_density_scale",
                                             &post_process_settings::volumetric_fog_density_scale,
                                             0.0f,
                                             k_max_volumetric_fog_density_scale),
                          "volumetric_fog_density_scale",
                          "  --volumetric-fog-density-scale <d>    volumetric fog density multiplier\n");
        with_post_surface(section.add_number("volumetric_fog_anisotropy",
                                             &post_process_settings::volumetric_fog_anisotropy,
                                             -k_max_volumetric_fog_anisotropy,
                                             k_max_volumetric_fog_anisotropy),
                          "volumetric_fog_anisotropy",
                          "  --volumetric-fog-anisotropy <g>       volumetric phase anisotropy, -0.99 to 0.99\n");
        with_post_surface(section.add_number("volumetric_fog_max_distance",
                                             &post_process_settings::volumetric_fog_max_distance,
                                             0.0f,
                                             k_max_volumetric_fog_distance),
                          "volumetric_fog_max_distance",
                          "  --volumetric-fog-max-distance <d>     distance the volumetric march stops at\n");
        with_post_surface(
            section.add_count(
                "volumetric_fog_steps", &post_process_settings::volumetric_fog_steps, 1, k_max_volumetric_fog_steps),
            "volumetric_fog_steps",
            "  --volumetric-fog-steps <n>            volumetric march steps, 1 to 128\n");
        with_post_surface(section.add_number("volumetric_fog_intensity",
                                             &post_process_settings::volumetric_fog_intensity,
                                             0.0f,
                                             k_max_volumetric_fog_intensity),
                          "volumetric_fog_intensity",
                          "  --volumetric-fog-intensity <i>        volumetric in-scattering scale\n");
        with_post_surface(section.add_text("grading_lut", &post_process_settings::grading_lut),
                          "grading_lut",
                          "  --grading-lut <path>                  colour-grading strip lut (n*n x n)\n");
        with_post_surface(
            section.add_number("grading_intensity", &post_process_settings::grading_intensity, 0.0f, 1.0f),
            "grading_intensity",
            "  --grading-intensity <i>               colour-grading blend, 0 to 1\n");
        with_post_surface(section.add_flag("depth_of_field", &post_process_settings::depth_of_field),
                          "depth_of_field",
                          "  --depth-of-field <on|off>             depth of field for the cameras whose lens asks\n");
        with_post_surface(section.add_choice(
                              "depth_of_field_quality",
                              [](std::string_view s) { return parse_depth_of_field_level(s).has_value(); },
                              [](post_process_settings& s, std::string_view text)
                              { s.depth_of_field_quality = *parse_depth_of_field_level(text); },
                              [](const post_process_settings& s) -> std::string
                              { return depth_of_field_level_name(s.depth_of_field_quality); },
                              "one of low|medium|high"),
                          "depth_of_field_quality",
                          "  --depth-of-field-quality <q>          depth-of-field gather: low, medium or high\n");
        with_post_surface(section.add_number("depth_of_field_max_radius",
                                             &post_process_settings::depth_of_field_max_radius,
                                             k_min_depth_of_field_max_radius,
                                             k_max_depth_of_field_max_radius),
                          "depth_of_field_max_radius",
                          "  --depth-of-field-max-radius <r>       largest blur, a fraction of the height\n");
        with_post_surface(section.add_flag("subsurface_scattering", &post_process_settings::subsurface_scattering),
                          "subsurface_scattering",
                          "  --subsurface-scattering <on|off>      screen-space diffusion under skin and wax\n");
        with_post_surface(section.add_choice(
                              "subsurface_scattering_quality",
                              [](std::string_view s) { return parse_subsurface_scattering_level(s).has_value(); },
                              [](post_process_settings& s, std::string_view text)
                              { s.subsurface_scattering_quality = *parse_subsurface_scattering_level(text); },
                              [](const post_process_settings& s) -> std::string
                              { return subsurface_scattering_level_name(s.subsurface_scattering_quality); },
                              "one of low|medium|high"),
                          "subsurface_scattering_quality",
                          "  --subsurface-scattering-quality <q>   low (pre-integrated), medium or high\n");
        with_post_surface(section.add_flag("motion_blur", &post_process_settings::motion_blur),
                          "motion_blur",
                          "  --motion-blur <on|off>                motion blur from the velocity buffer\n");
        with_post_surface(section.add_number("motion_blur_intensity",
                                             &post_process_settings::motion_blur_intensity,
                                             0.0f,
                                             k_max_motion_blur_intensity),
                          "motion_blur_intensity",
                          "  --motion-blur-intensity <s>           shutter scale, 0 to 2\n");
        with_post_surface(section.add_count("motion_blur_samples",
                                            &post_process_settings::motion_blur_samples,
                                            k_min_motion_blur_samples,
                                            k_max_motion_blur_samples),
                          "motion_blur_samples",
                          "  --motion-blur-samples <n>             taps per pixel, 2 to 32\n");
        with_post_surface(section.add_number("motion_blur_max_radius",
                                             &post_process_settings::motion_blur_max_radius,
                                             k_min_motion_blur_radius,
                                             k_max_motion_blur_radius),
                          "motion_blur_max_radius",
                          "  --motion-blur-max-radius <px>         longest blur in pixels, 1 to 256\n");
        with_post_surface(section.add_flag("auto_exposure", &post_process_settings::auto_exposure),
                          "auto_exposure",
                          "  --auto-exposure <on|off>              eye adaptation instead of --exposure\n");
        with_post_surface(section.add_number("auto_exposure_min_ev",
                                             &post_process_settings::auto_exposure_min_ev,
                                             k_min_exposure_ev,
                                             k_max_exposure_ev),
                          "auto_exposure_min_ev",
                          "  --auto-exposure-min-ev <ev>           lowest metered brightness, in ev100\n");
        with_post_surface(section.add_number("auto_exposure_max_ev",
                                             &post_process_settings::auto_exposure_max_ev,
                                             k_min_exposure_ev,
                                             k_max_exposure_ev),
                          "auto_exposure_max_ev",
                          "  --auto-exposure-max-ev <ev>           highest metered brightness, in ev100\n");
        with_post_surface(
            section.add_number(
                "auto_exposure_speed_up", &post_process_settings::auto_exposure_speed_up, 0.0f, k_max_exposure_speed),
            "auto_exposure_speed_up",
            "  --auto-exposure-speed-up <r>          adaptation rate toward brighter\n");
        with_post_surface(section.add_number("auto_exposure_speed_down",
                                             &post_process_settings::auto_exposure_speed_down,
                                             0.0f,
                                             k_max_exposure_speed),
                          "auto_exposure_speed_down",
                          "  --auto-exposure-speed-down <r>        adaptation rate toward darker\n");
        with_post_surface(section.add_number("auto_exposure_compensation",
                                             &post_process_settings::auto_exposure_compensation,
                                             -k_max_exposure_compensation,
                                             k_max_exposure_compensation),
                          "auto_exposure_compensation",
                          "  --auto-exposure-compensation <stops>  stops added to the adapted exposure\n");
        with_post_surface(section.add_flag("lens_flare", &post_process_settings::lens_flare),
                          "lens_flare",
                          "  --lens-flare <on|off>                 lens flare for the cameras that ask\n");
        with_post_surface(
            section.add_number(
                "lens_flare_threshold", &post_process_settings::lens_flare_threshold, 0.0f, k_max_lens_flare_threshold),
            "lens_flare_threshold",
            "  --lens-flare-threshold <t>            brightness past bloom's threshold to flare\n");
        with_post_surface(
            section.add_count(
                "lens_flare_ghosts", &post_process_settings::lens_flare_ghosts, 0, k_max_lens_flare_ghosts),
            "lens_flare_ghosts",
            "  --lens-flare-ghosts <n>               ghosts in the flare's row, 0 to 8\n");
        with_post_surface(section.add_number(
                              "lens_flare_ghost_spacing", &post_process_settings::lens_flare_ghost_spacing, 0.0f, 1.0f),
                          "lens_flare_ghost_spacing",
                          "  --lens-flare-ghost-spacing <s>        step between ghosts, 0 to 1\n");
        with_post_surface(section.add_number("lens_flare_halo_radius",
                                             &post_process_settings::lens_flare_halo_radius,
                                             0.0f,
                                             k_max_lens_flare_halo_radius),
                          "lens_flare_halo_radius",
                          "  --lens-flare-halo-radius <r>          halo radius in image heights\n");
        with_post_surface(section.add_number("lens_flare_halo_strength",
                                             &post_process_settings::lens_flare_halo_strength,
                                             0.0f,
                                             k_max_lens_flare_halo_strength),
                          "lens_flare_halo_strength",
                          "  --lens-flare-halo-strength <s>        halo brightness beside the ghosts\n");
        with_post_surface(section.add_number("lens_flare_dispersion",
                                             &post_process_settings::lens_flare_dispersion,
                                             0.0f,
                                             k_max_lens_flare_dispersion),
                          "lens_flare_dispersion",
                          "  --lens-flare-dispersion <d>           colour split in image heights\n");
        with_post_surface(section.add_flag("chromatic_aberration", &post_process_settings::chromatic_aberration),
                          "chromatic_aberration",
                          "  --chromatic-aberration <on|off>       colour fringes for the cameras that ask\n");
        with_post_surface(section.add_count("chromatic_aberration_samples",
                                            &post_process_settings::chromatic_aberration_samples,
                                            k_min_chromatic_aberration_samples,
                                            k_max_chromatic_aberration_samples),
                          "chromatic_aberration_samples",
                          "  --chromatic-aberration-samples <n>    samples per pixel, 3 to 16\n");
        with_post_surface(section.add_flag("vignette", &post_process_settings::vignette),
                          "vignette",
                          "  --vignette <on|off>                   dark corners for the cameras that ask\n");
        with_post_surface(
            section.add_number(
                "vignette_smoothness", &post_process_settings::vignette_smoothness, k_min_vignette_smoothness, 1.0f),
            "vignette_smoothness",
            "  --vignette-smoothness <s>             how far in from the corners it starts\n");
        with_post_surface(
            section.add_number("vignette_roundness", &post_process_settings::vignette_roundness, 0.0f, 1.0f),
            "vignette_roundness",
            "  --vignette-roundness <r>              0 the image's shape, 1 round\n");
        with_post_surface(section.add_flag("film_grain", &post_process_settings::film_grain),
                          "film_grain",
                          "  --film-grain <on|off>                 film grain for the cameras that ask\n");
        with_post_surface(
            section.add_number("film_grain_size", &post_process_settings::film_grain_size, 1.0f, k_max_film_grain_size),
            "film_grain_size",
            "  --film-grain-size <px>                grain size in pixels, 1 to 8\n");
        with_post_surface(
            section.add_number("film_grain_response", &post_process_settings::film_grain_response, 0.0f, 1.0f),
            "film_grain_response",
            "  --film-grain-response <r>             0 grain everywhere, 1 mid-tones only\n");
        with_post_surface(section.add_flag("sharpen", &post_process_settings::sharpen),
                          "sharpen",
                          "  --sharpen <on|off>                    sharpening for the cameras that ask\n");
        with_post_surface(
            section.add_number(
                "sharpen_radius", &post_process_settings::sharpen_radius, k_min_sharpen_radius, k_max_sharpen_radius),
            "sharpen_radius",
            "  --sharpen-radius <px>                 neighbour distance in pixels, 0.5 to 2\n");

        section.set_log_resolved(
            [](const post_process_settings& s)
            {
                LOG_INF("Post settings: exposure=%.2f tonemap=%s bloom=%s (threshold=%.2f knee=%.2f strength=%.2f) "
                        "taa_feedback=%.2f fxaa=%s volumetric_fog=%s (density_scale=%.2f anisotropy=%.2f "
                        "max_distance=%.1f steps=%u intensity=%.2f)",
                        static_cast<double>(s.exposure),
                        tonemap_curve_name(s.tonemap),
                        core::on_off(s.bloom),
                        static_cast<double>(s.bloom_threshold),
                        static_cast<double>(s.bloom_knee),
                        static_cast<double>(s.bloom_strength),
                        static_cast<double>(s.taa_feedback),
                        core::on_off(s.fxaa),
                        core::on_off(s.volumetric_fog),
                        static_cast<double>(s.volumetric_fog_density_scale),
                        static_cast<double>(s.volumetric_fog_anisotropy),
                        static_cast<double>(s.volumetric_fog_max_distance),
                        s.volumetric_fog_steps,
                        static_cast<double>(s.volumetric_fog_intensity));
                LOG_INF("Post settings: grading_lut='%s' grading_intensity=%.2f motion_blur=%s (intensity=%.2f "
                        "samples=%u max_radius=%.1f) auto_exposure=%s (ev=[%.1f, %.1f] speed_up=%.2f speed_down=%.2f "
                        "compensation=%.2f)",
                        s.grading_lut.empty() ? "(off)" : s.grading_lut.c_str(),
                        static_cast<double>(s.grading_intensity),
                        core::on_off(s.motion_blur),
                        static_cast<double>(s.motion_blur_intensity),
                        s.motion_blur_samples,
                        static_cast<double>(s.motion_blur_max_radius),
                        core::on_off(s.auto_exposure),
                        static_cast<double>(s.auto_exposure_min_ev),
                        static_cast<double>(s.auto_exposure_max_ev),
                        static_cast<double>(s.auto_exposure_speed_up),
                        static_cast<double>(s.auto_exposure_speed_down),
                        static_cast<double>(s.auto_exposure_compensation));
                LOG_INF("Post settings: ambient_occlusion=%s (radius=%.2f intensity=%.2f quality=%s)",
                        core::on_off(s.ambient_occlusion),
                        static_cast<double>(s.ambient_occlusion_radius),
                        static_cast<double>(s.ambient_occlusion_intensity),
                        ambient_occlusion_level_name(s.ambient_occlusion_quality));
                LOG_INF("Post settings: screen_space_reflections=%s (max_distance=%.1f thickness=%.2f "
                        "max_roughness=%.2f steps=%u)",
                        core::on_off(s.screen_space_reflections),
                        static_cast<double>(s.screen_space_reflection_max_distance),
                        static_cast<double>(s.screen_space_reflection_thickness),
                        static_cast<double>(s.screen_space_reflection_max_roughness),
                        s.screen_space_reflection_steps);
                LOG_INF("Post settings: depth_of_field=%s (quality=%s max_radius=%.3f)",
                        core::on_off(s.depth_of_field),
                        depth_of_field_level_name(s.depth_of_field_quality),
                        static_cast<double>(s.depth_of_field_max_radius));
                LOG_INF("Post settings: subsurface_scattering=%s (quality=%s)",
                        core::on_off(s.subsurface_scattering),
                        subsurface_scattering_level_name(s.subsurface_scattering_quality));
                LOG_INF("Post settings: lens_flare=%s (threshold=%.2f ghosts=%u ghost_spacing=%.2f halo_radius=%.2f "
                        "halo_strength=%.2f dispersion=%.4f)",
                        core::on_off(s.lens_flare),
                        static_cast<double>(s.lens_flare_threshold),
                        s.lens_flare_ghosts,
                        static_cast<double>(s.lens_flare_ghost_spacing),
                        static_cast<double>(s.lens_flare_halo_radius),
                        static_cast<double>(s.lens_flare_halo_strength),
                        static_cast<double>(s.lens_flare_dispersion));
                LOG_INF("Post settings: chromatic_aberration=%s (samples=%u) vignette=%s (smoothness=%.2f "
                        "roundness=%.2f) film_grain=%s (size=%.2f response=%.2f) sharpen=%s (radius=%.2f)",
                        core::on_off(s.chromatic_aberration),
                        s.chromatic_aberration_samples,
                        core::on_off(s.vignette),
                        static_cast<double>(s.vignette_smoothness),
                        static_cast<double>(s.vignette_roundness),
                        core::on_off(s.film_grain),
                        static_cast<double>(s.film_grain_size),
                        static_cast<double>(s.film_grain_response),
                        core::on_off(s.sharpen),
                        static_cast<double>(s.sharpen_radius));
            });
    }
} // namespace rendering_engine
