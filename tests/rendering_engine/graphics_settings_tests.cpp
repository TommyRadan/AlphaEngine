// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <map>
#include <span>
#include <string>
#include <vector>

#include <alpha/config.hpp>
#include <core/settings_registry.hpp>
#include <rendering_engine/camera/camera_settings.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/settings_registration.hpp>

namespace
{
    struct registered_graphics
    {
        rendering_engine::graphics_settings graphics;
        rendering_engine::camera_settings camera;
        rendering_engine::shadow_settings shadows;
        core::settings_registry registry;

        registered_graphics()
        {
            rendering_engine::register_settings(registry, graphics, camera, shadows);
        }

        void apply_command_line(std::vector<const char*> args)
        {
            registry.apply_command_line(registry.parse_command_line(std::span<const char* const>{args}));
        }
    };
} // namespace

TEST_CASE("graphics settings: anisotropy is a graphics setting listed by --help")
{
    registered_graphics s;
    CHECK(s.graphics.anisotropy == 8u);
    CHECK(s.registry.help_lines_for("graphics").find("--anisotropy <n>") != std::string::npos);

    SUBCASE("the command line sets it")
    {
        s.apply_command_line({"--anisotropy", "4"});
        CHECK(s.graphics.anisotropy == 4u);
    }

    SUBCASE("1 turns it off and values outside 1 to 16 are rejected")
    {
        s.apply_command_line({"--anisotropy", "1"});
        CHECK(s.graphics.anisotropy == 1u);
        s.apply_command_line({"--anisotropy", "0"});
        CHECK(s.graphics.anisotropy == 1u);
        s.apply_command_line({"--anisotropy", "17"});
        CHECK(s.graphics.anisotropy == 1u);
    }

    SUBCASE("the environment sets it")
    {
        const std::map<std::string, std::string> environment{{"ALPHAENGINE_ANISOTROPY", "16"}};
        s.registry.apply_environment(
            [&environment](const char* name) -> const char*
            {
                const auto it = environment.find(name);
                return it == environment.end() ? nullptr : it->second.c_str();
            });
        CHECK(s.graphics.anisotropy == 16u);
    }
}

TEST_CASE("graphics settings: the ground grid starts hidden and --ground-grid or the environment shows it")
{
    registered_graphics s;
    CHECK_FALSE(s.graphics.ground_grid);
    CHECK(s.registry.help_lines_for("graphics").find("--ground-grid") != std::string::npos);

    SUBCASE("the command line shows it")
    {
        s.apply_command_line({"--ground-grid"});
        CHECK(s.graphics.ground_grid);
    }

    SUBCASE("the environment shows it")
    {
        const std::map<std::string, std::string> environment{{"ALPHAENGINE_GROUND_GRID", "1"}};
        s.registry.apply_environment(
            [&environment](const char* name) -> const char*
            {
                const auto it = environment.find(name);
                return it == environment.end() ? nullptr : it->second.c_str();
            });
        CHECK(s.graphics.ground_grid);
    }
}

TEST_CASE("graphics settings: the backend, the d3d12 adapter and the d3d12 debug layer")
{
    using rendering_engine::d3d12_adapter;
    using rendering_engine::graphics_backend;
    using rendering_engine::gpu::debug_layer_mode;

    registered_graphics s;
    CHECK(s.graphics.backend == rendering_engine::default_graphics_backend);
    CHECK(s.graphics.adapter == d3d12_adapter::hardware);
    CHECK(s.graphics.debug_layer == debug_layer_mode::automatic);

    SUBCASE("the command line names d3d12, warp and each debug-layer mode")
    {
        s.apply_command_line({"--backend", "d3d12", "--d3d12-adapter", "warp", "--d3d12-debug-layer", "on"});
        CHECK(s.graphics.backend == graphics_backend::d3d12);
        CHECK(s.graphics.adapter == d3d12_adapter::warp);
        CHECK(s.graphics.debug_layer == debug_layer_mode::on);
        s.apply_command_line({"--d3d12-debug-layer", "gpu"});
        CHECK(s.graphics.debug_layer == debug_layer_mode::gpu_validation);
        s.apply_command_line({"--d3d12-debug-layer", "off"});
        CHECK(s.graphics.debug_layer == debug_layer_mode::off);
    }

    SUBCASE("an unknown value keeps the setting")
    {
        s.apply_command_line({"--backend", "opengl", "--d3d12-adapter", "fastest", "--d3d12-debug-layer", "loud"});
        CHECK(s.graphics.backend == rendering_engine::default_graphics_backend);
        CHECK(s.graphics.adapter == d3d12_adapter::hardware);
        CHECK(s.graphics.debug_layer == debug_layer_mode::automatic);
    }

    SUBCASE("the environment selects them too")
    {
        const std::map<std::string, std::string> environment{{"ALPHAENGINE_GRAPHICS_BACKEND", "D3D12"},
                                                             {"ALPHAENGINE_D3D12_ADAPTER", "warp"}};
        s.registry.apply_environment(
            [&environment](const char* name) -> const char*
            {
                const auto it = environment.find(name);
                return it == environment.end() ? nullptr : it->second.c_str();
            });
        CHECK(s.graphics.backend == graphics_backend::d3d12);
        CHECK(s.graphics.adapter == d3d12_adapter::warp);
    }
}

TEST_CASE("graphics settings: the webgpu device asks for the adapter's limits, the desktop tier or the core tier")
{
    using rendering_engine::webgpu_limits;

    registered_graphics s;
    CHECK(s.graphics.webgpu_device_limits == webgpu_limits::adapter);
    s.apply_command_line({"--webgpu-limits", "desktop"});
    CHECK(s.graphics.webgpu_device_limits == webgpu_limits::desktop);
    CHECK(std::string(webgpu_limits_name(webgpu_limits::desktop)) == "desktop");
    s.apply_command_line({"--webgpu-limits", "core"});
    CHECK(s.graphics.webgpu_device_limits == webgpu_limits::core);
    s.apply_command_line({"--webgpu-limits", "most"});
    CHECK(s.graphics.webgpu_device_limits == webgpu_limits::core);
    s.registry.apply_environment(
        [](const char* name) -> const char*
        { return std::string_view(name) == "ALPHAENGINE_WEBGPU_LIMITS" ? "Adapter" : nullptr; });
    CHECK(s.graphics.webgpu_device_limits == webgpu_limits::adapter);
    CHECK(s.registry.help_lines_for("graphics").find("--webgpu-limits <l>") != std::string::npos);
}

TEST_CASE("graphics settings: a game supports the reduced lit path only once a setting says so")
{
    registered_graphics s;
    CHECK_FALSE(s.graphics.reduced_lit_path);
    SUBCASE("a project's settings")
    {
        CHECK(s.registry.apply_json(R"({"graphics": {"reduced_lit_path": true}})", core::settings_layer::project));
    }
    SUBCASE("the command line")
    {
        s.apply_command_line({"--reduced-lit-path", "on"});
    }
    CHECK(s.graphics.reduced_lit_path);
}

TEST_CASE("graphics settings: the backend names metal, by any case, the default on apple platforms")
{
    registered_graphics s;
    // The build's default backend (graphics_settings.hpp): Metal on Apple
    // platforms, else Vulkan, else Direct3D 12, else, in a build with no GPU
    // backend, the null one.
    CHECK(s.graphics.backend == rendering_engine::default_graphics_backend);
#if defined(__APPLE__) && ALPHA_WITH_METAL
    CHECK(rendering_engine::default_graphics_backend == rendering_engine::graphics_backend::metal);
#elif ALPHA_WITH_VULKAN
    CHECK(rendering_engine::default_graphics_backend == rendering_engine::graphics_backend::vulkan);
#endif
    CHECK(s.registry.help_lines_for("graphics").find("--backend <name>") != std::string::npos);

    s.apply_command_line({"--backend", "Metal"});
    CHECK(s.graphics.backend == rendering_engine::graphics_backend::metal);
    CHECK(std::string{rendering_engine::graphics_backend_name(s.graphics.backend)} == "metal");
    s.apply_command_line({"--backend", "vulkan"});
    CHECK(s.graphics.backend == rendering_engine::graphics_backend::vulkan);
}

TEST_CASE("graphics settings: the null backend runs headless at a frame rate of its own")
{
    registered_graphics s;
    CHECK(s.graphics.headless_frame_rate == 60);
    s.apply_command_line({"--backend", "Null", "--headless-frame-rate", "30"});
    CHECK(s.graphics.backend == rendering_engine::graphics_backend::null);
    CHECK(std::string{rendering_engine::graphics_backend_name(s.graphics.backend)} == "null");
    CHECK(s.graphics.headless_frame_rate == 30);
    s.apply_command_line({"--headless-frame-rate", "0"});
    CHECK(s.graphics.headless_frame_rate == 0);
}

TEST_CASE("graphics settings: frame generation is off, and its generator is the engine's own unless named")
{
    using rendering_engine::frame_generator_kind;

    registered_graphics s;
    CHECK_FALSE(s.graphics.frame_generation);
    CHECK(s.graphics.frame_generator == frame_generator_kind::automatic);
    CHECK(s.registry.help_lines_for("graphics").find("--frame-generator <name>") != std::string::npos);

    s.apply_command_line({"--frame-generation", "--frame-generator", "copy"});
    CHECK(s.graphics.frame_generation);
    CHECK(s.graphics.frame_generator == frame_generator_kind::copy);
    s.apply_command_line({"--frame-generator", "AUTO"});
    CHECK(s.graphics.frame_generator == frame_generator_kind::automatic);
    // An unknown generator keeps the setting.
    s.apply_command_line({"--frame-generator", "dlss"});
    CHECK(s.graphics.frame_generator == frame_generator_kind::automatic);
    CHECK(std::string{rendering_engine::frame_generator_kind_name(frame_generator_kind::copy)} == "copy");
}

TEST_CASE("graphics settings: the upscaler, its quality preset and an explicit render scale")
{
    using rendering_engine::upscaler_kind;
    using rendering_engine::upscaler_quality_mode;

    registered_graphics s;
    CHECK(s.graphics.upscaler == upscaler_kind::taa);
    CHECK(s.graphics.upscaler_quality == upscaler_quality_mode::native);
    CHECK(s.graphics.render_scale == 0.0f);
    const std::string help = s.registry.help_lines_for("graphics");
    CHECK(help.find("--upscaler <name>") != std::string::npos);
    CHECK(help.find("--upscaler-quality <q>") != std::string::npos);
    CHECK(help.find("--render-scale <s>") != std::string::npos);

    SUBCASE("the command line names fsr2 and each preset")
    {
        s.apply_command_line({"--upscaler", "fsr2", "--upscaler-quality", "ultra_performance"});
        CHECK(s.graphics.upscaler == upscaler_kind::fsr2);
        CHECK(s.graphics.upscaler_quality == upscaler_quality_mode::ultra_performance);
        for (const upscaler_quality_mode quality : {upscaler_quality_mode::native,
                                                    upscaler_quality_mode::quality,
                                                    upscaler_quality_mode::balanced,
                                                    upscaler_quality_mode::performance})
        {
            s.apply_command_line({"--upscaler-quality", rendering_engine::upscaler_quality_mode_name(quality)});
            CHECK(s.graphics.upscaler_quality == quality);
        }
        s.apply_command_line({"--upscaler", "TAA"});
        CHECK(s.graphics.upscaler == upscaler_kind::taa);
    }

    SUBCASE("an unknown value keeps the setting")
    {
        s.apply_command_line({"--upscaler", "dlss", "--upscaler-quality", "extreme"});
        CHECK(s.graphics.upscaler == upscaler_kind::taa);
        CHECK(s.graphics.upscaler_quality == upscaler_quality_mode::native);
    }

    SUBCASE("the environment selects them too")
    {
        const std::map<std::string, std::string> environment{{"ALPHAENGINE_UPSCALER", "FSR2"},
                                                             {"ALPHAENGINE_UPSCALER_QUALITY", "balanced"},
                                                             {"ALPHAENGINE_RENDER_SCALE", "0.75"}};
        s.registry.apply_environment(
            [&environment](const char* name) -> const char*
            {
                const auto it = environment.find(name);
                return it == environment.end() ? nullptr : it->second.c_str();
            });
        CHECK(s.graphics.upscaler == upscaler_kind::fsr2);
        CHECK(s.graphics.upscaler_quality == upscaler_quality_mode::balanced);
        CHECK(s.graphics.render_scale == 0.75f);
    }

    SUBCASE("a later layer's 0 hands a set render scale back to the preset; above 1 is rejected")
    {
        CHECK(s.registry.apply_json(R"({"graphics": {"render_scale": 0.5, "upscaler_quality": "performance"}})"));
        CHECK(s.graphics.render_scale == 0.5f);
        CHECK(s.graphics.upscaler_quality == upscaler_quality_mode::performance);
        s.apply_command_line({"--render-scale", "0"});
        CHECK(s.graphics.render_scale == 0.0f);
        s.apply_command_line({"--render-scale", "1.5"});
        CHECK(s.graphics.render_scale == 0.0f);
    }
}

TEST_CASE("graphics settings: hdr output starts off at the display's paper white, set by name, number and environment")
{
    using rendering_engine::hdr_output_mode;
    registered_graphics s;
    CHECK(s.graphics.hdr_output == hdr_output_mode::off);
    CHECK(s.graphics.paper_white == 0.0f);
    const std::string help = s.registry.help_lines_for("graphics");
    CHECK(help.find("--hdr-output <mode>") != std::string::npos);
    CHECK(help.find("--paper-white <nits>") != std::string::npos);
    CHECK(help.find("--hdr-peak <nits>") != std::string::npos);
    CHECK(s.graphics.hdr_peak == 0.0f);

    SUBCASE("the command line names each mode, in any case")
    {
        for (const hdr_output_mode mode :
             {hdr_output_mode::automatic, hdr_output_mode::hdr10, hdr_output_mode::scrgb, hdr_output_mode::off})
        {
            s.apply_command_line({"--hdr-output", rendering_engine::hdr_output_mode_name(mode)});
            CHECK(s.graphics.hdr_output == mode);
        }
        s.apply_command_line({"--hdr-output", "HDR10", "--paper-white", "240", "--hdr-peak", "1400"});
        CHECK(s.graphics.hdr_output == hdr_output_mode::hdr10);
        CHECK(s.graphics.paper_white == 240.0f);
        CHECK(s.graphics.hdr_peak == 1400.0f);
    }

    SUBCASE("an unknown mode or a paper white out of range keeps the setting")
    {
        s.apply_command_line({"--hdr-output", "dolby", "--paper-white", "20000"});
        CHECK(s.graphics.hdr_output == hdr_output_mode::off);
        CHECK(s.graphics.paper_white == 0.0f);
    }

    SUBCASE("the environment and settings.json set them too")
    {
        const std::map<std::string, std::string> environment{{"ALPHAENGINE_HDR_OUTPUT", "auto"},
                                                             {"ALPHAENGINE_PAPER_WHITE", "300"}};
        s.registry.apply_environment(
            [&environment](const char* name) -> const char*
            {
                const auto it = environment.find(name);
                return it == environment.end() ? nullptr : it->second.c_str();
            });
        CHECK(s.graphics.hdr_output == hdr_output_mode::automatic);
        CHECK(s.graphics.paper_white == 300.0f);
        CHECK(s.registry.apply_json(R"({"graphics": {"hdr_output": "scrgb", "paper_white": 160}})"));
        CHECK(s.graphics.hdr_output == hdr_output_mode::scrgb);
        CHECK(s.graphics.paper_white == 160.0f);
    }
}

TEST_CASE("gpu devices: a backend is available exactly when the build has it, and the default is one of them")
{
    using rendering_engine::gpu::backend_available;
    using rendering_engine::gpu::backend_type;

    CHECK(backend_available(backend_type::vulkan) == alpha::config::vulkan);
    CHECK(backend_available(backend_type::d3d12) == alpha::config::d3d12);
    CHECK(backend_available(backend_type::metal) == alpha::config::metal);
    CHECK(backend_available(backend_type::webgpu) == alpha::config::webgpu);
#if !defined(_WIN32)
    CHECK_FALSE(backend_available(backend_type::d3d12));
#endif
#if !defined(__APPLE__)
    CHECK_FALSE(backend_available(backend_type::metal));
#endif
    switch (rendering_engine::default_graphics_backend)
    {
    case rendering_engine::graphics_backend::vulkan:
        CHECK(backend_available(backend_type::vulkan));
        break;
    case rendering_engine::graphics_backend::d3d12:
        CHECK(backend_available(backend_type::d3d12));
        break;
    case rendering_engine::graphics_backend::metal:
        CHECK(backend_available(backend_type::metal));
        break;
    case rendering_engine::graphics_backend::webgpu:
        CHECK(backend_available(backend_type::webgpu));
        break;
    case rendering_engine::graphics_backend::null:
        // A build with no GPU backend.
        CHECK_FALSE(alpha::config::vulkan);
        CHECK_FALSE(alpha::config::d3d12);
        CHECK_FALSE(alpha::config::metal);
        break;
    }
    // The null backend is in every build.
    CHECK(backend_available(backend_type::null));
}

TEST_CASE("gpu textures: the anisotropy a sampler gets follows the device's feature and limit")
{
    using rendering_engine::gpu::effective_anisotropy;

    CHECK(effective_anisotropy(8.0f, true, 16.0f) == 8.0f);
    CHECK(effective_anisotropy(16.0f, true, 4.0f) == 4.0f);
    CHECK(effective_anisotropy(8.0f, false, 16.0f) == 1.0f);
    CHECK(effective_anisotropy(1.0f, true, 16.0f) == 1.0f);
    CHECK(effective_anisotropy(0.0f, true, 16.0f) == 1.0f);
    CHECK(effective_anisotropy(8.0f, true, 1.0f) == 1.0f);

    // Textures opt in; the default descriptor samples isotropically.
    CHECK_FALSE(rendering_engine::gpu::texture_descriptor{}.anisotropic);
}
