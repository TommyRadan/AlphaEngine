// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/settings.hpp>
#include <core/settings_registry.hpp>
#include <core/settings_sources.hpp>
#include <rendering_engine/camera/camera_settings.hpp>
#include <rendering_engine/graphics_preset.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/settings_registration.hpp>
#include <rendering_engine/upscaler_selection.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using rendering_engine::graphics_backend;

    // The renderer's settings, resolved as the application resolves them.
    struct resolved_graphics
    {
        rendering_engine::graphics_settings graphics;
        rendering_engine::camera_settings camera;
        rendering_engine::shadow_settings shadows;
        core::settings_registry registry;
        core::settings_sources sources;

        resolved_graphics()
        {
            rendering_engine::register_settings(registry, graphics, camera, shadows);
        }

        // With @p arguments on the command line, @p project as the project's settings and @p file as the user's.
        void resolve(std::vector<const char*> arguments, const std::string& project = "{}", const char* file = "{}")
        {
            const tests::temporary_directory directory;
            directory.write_file("settings.json", file);
            arguments.insert(arguments.begin(), "alpha_tests");
            arguments.push_back(nullptr);
            const std::vector<std::string> layers{project};
            sources = core::load_settings(
                          registry,
                          static_cast<int>(arguments.size() - 1),
                          const_cast<char* const*>(arguments.data()),
                          [&directory] { return directory.path(); },
                          layers,
                          [this] { return rendering_engine::graphics_preset(graphics.backend); })
                          .sources;
        }
    };
} // namespace

TEST_CASE("graphics preset: the WebGPU backend starts with every value of the web preset")
{
    resolved_graphics settings;
    SUBCASE("the command line names the backend")
    {
        settings.resolve({"--backend", "webgpu"});
    }
    SUBCASE("the project names the backend")
    {
        settings.resolve({}, R"({"graphics": {"backend": "webgpu"}})");
    }

    const nlohmann::json preset = rendering_engine::web_graphics_preset();
    REQUIRE_FALSE(preset.empty());
    for (const auto& [section, values] : preset.items())
    {
        for (const auto& [key, value] : values.items())
        {
            CAPTURE(section);
            CAPTURE(key);
            const core::settings_value_source* source = settings.sources.find(section, key);
            REQUIRE(source != nullptr);
            CHECK(source->layer == core::settings_layer::preset);
            CHECK(source->value == value);
            std::string name = section;
            name.append(".").append(key);
            CHECK(settings.registry.value(name) == value);
        }
    }
}

TEST_CASE("graphics preset: a game's setting, the user's and the command line's override the web preset")
{
    REQUIRE(rendering_engine::web_graphics_preset()["graphics"]["dynamic_gi"] == false);
    resolved_graphics settings;
    core::settings_layer expected = core::settings_layer::preset;
    SUBCASE("the project's settings")
    {
        settings.resolve({"--backend", "webgpu"}, R"({"graphics": {"dynamic_gi": true}})");
        expected = core::settings_layer::project;
    }
    SUBCASE("the user's settings file")
    {
        settings.resolve({"--backend", "webgpu"}, "{}", R"({"graphics": {"dynamic_gi": true}})");
        expected = core::settings_layer::settings_file;
    }
    SUBCASE("the command line")
    {
        settings.resolve({"--backend", "webgpu", "--dynamic-gi", "on"});
        expected = core::settings_layer::command_line;
    }

    CHECK(settings.graphics.dynamic_gi);
    const core::settings_value_source* source = settings.sources.find("graphics", "dynamic_gi");
    REQUIRE(source != nullptr);
    CHECK(source->layer == expected);
    REQUIRE(source->value_from(core::settings_layer::preset) != nullptr);
    CHECK(*source->value_from(core::settings_layer::preset) == false);
    // The preset's other values stay.
    CHECK_FALSE(settings.graphics.mesh_shaders);
}

TEST_CASE("graphics preset: every other backend starts with the compiled defaults")
{
    for (const graphics_backend backend :
         {graphics_backend::vulkan, graphics_backend::d3d12, graphics_backend::metal, graphics_backend::null})
    {
        CAPTURE(rendering_engine::graphics_backend_name(backend));
        CHECK(rendering_engine::graphics_preset(backend).empty());
    }

    resolved_graphics settings;
    settings.resolve({"--backend", "vulkan"});
    CHECK(settings.graphics.mesh_shaders == rendering_engine::graphics_settings{}.mesh_shaders);
    for (const core::settings_value_source& source : settings.sources.values())
    {
        CAPTURE(source.key);
        CHECK(source.value_from(core::settings_layer::preset) == nullptr);
    }
}

TEST_CASE("graphics preset: the passes the web preset turns off are ones the feature plan falls back from on WebGPU")
{
    using rendering_engine::render_feature;
    const rendering_engine::render_feature_plan plan = rendering_engine::plan_render_features(
        rendering_engine::render_device_profile(rendering_engine::gpu::backend_type::webgpu));
    CHECK_FALSE(plan.runs(render_feature::mesh_shader_clusters));
    CHECK_FALSE(plan.runs(render_feature::async_compute));
    CHECK_FALSE(plan.runs(render_feature::dynamic_irradiance));
    CHECK_FALSE(plan.runs(render_feature::fsr2));
}

TEST_CASE("graphics preset: the web preset renders at the output's scale, its maps within WebGPU's default limits")
{
    resolved_graphics settings;
    settings.resolve({"--backend", "webgpu"});
    CHECK(rendering_engine::select_upscaler(settings.graphics, {}).render_scale == 1.0f);
    const rendering_engine::render_feature_plan plan = rendering_engine::plan_render_features(
        rendering_engine::render_device_profile(rendering_engine::gpu::backend_type::webgpu));
    for (const uint32_t size : {settings.shadows.resolution, settings.shadows.atlas_size})
    {
        CHECK(plan.clamp_texture_size(size) == size);
    }

    // The scale a game asks for, by its upscaler's quality or outright, is the one it gets.
    settings.resolve({"--backend", "webgpu"}, R"({"graphics": {"render_scale": 0.5}})");
    CHECK(rendering_engine::select_upscaler(settings.graphics, {}).render_scale == 0.5f);
}

TEST_CASE("graphics preset: the backend that runs is the one named, or the build's default where it lacks it")
{
    using rendering_engine::default_graphics_backend;
    for (const graphics_backend backend : {graphics_backend::vulkan,
                                           graphics_backend::d3d12,
                                           graphics_backend::metal,
                                           graphics_backend::webgpu,
                                           graphics_backend::null})
    {
        CAPTURE(rendering_engine::graphics_backend_name(backend));
        const bool available = rendering_engine::gpu::backend_available(rendering_engine::gpu_backend_type(backend));
        CHECK(rendering_engine::running_graphics_backend(backend) == (available ? backend : default_graphics_backend));
    }
}
