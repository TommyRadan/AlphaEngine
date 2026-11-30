// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <map>
#include <span>
#include <string>
#include <vector>

#include <core/settings_registry.hpp>
#include <rendering_engine/camera/camera_settings.hpp>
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
