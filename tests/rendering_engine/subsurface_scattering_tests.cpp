// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <map>
#include <span>
#include <string>
#include <vector>

#include <core/math/mat4.hpp>
#include <core/settings_registry.hpp>
#include <rendering_engine/materials/subsurface_profiles.hpp>
#include <rendering_engine/passes/subsurface_scattering_pass.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/post_settings.hpp>
#include <rendering_engine/settings_registration.hpp>

namespace
{
    namespace re = rendering_engine;
} // namespace

TEST_CASE("subsurface profiles: materials with the same profile share its number while any holds it")
{
    re::subsurface_profiles profiles;
    const uint32_t skin = profiles.acquire({1.0f, 0.37f, 0.3f}, 0.01f);
    CHECK(skin == 1);
    CHECK(profiles.acquire({1.0f, 0.37f, 0.3f}, 0.01f) == skin);
    const uint32_t wax = profiles.acquire({1.0f, 0.8f, 0.5f}, 0.02f);
    CHECK(wax == 2);
    CHECK(profiles.count() == 2);
    const re::subsurface_profiles::table_type table = profiles.table();
    CHECK(table[0].w == 0.0f);
    CHECK(table[skin].y == 0.37f);
    CHECK(table[wax].w == 0.02f);

    // The last hold frees the number, which the next new profile takes.
    profiles.release(skin);
    CHECK(profiles.table()[skin].w == 0.01f);
    profiles.release(skin);
    CHECK(profiles.table()[skin].w == 0.0f);
    CHECK(profiles.count() == 1);
    CHECK(profiles.acquire({0.5f, 0.5f, 0.5f}, 0.1f) == skin);

    // Releasing none or a free number changes nothing.
    const uint64_t revision = profiles.revision();
    profiles.release(0);
    profiles.release(200);
    CHECK(profiles.revision() == revision);
}

TEST_CASE("subsurface profiles: a profile that scatters nothing, or a full table, has no number")
{
    re::subsurface_profiles profiles;
    CHECK(profiles.acquire({1.0f, 1.0f, 1.0f}, 0.0f) == 0);
    CHECK(profiles.acquire({0.0f, 0.0f, 0.0f}, 0.1f) == 0);
    for (uint32_t i = 1; i <= re::subsurface_profiles::capacity; ++i)
    {
        CHECK(profiles.acquire({1.0f, 1.0f, 1.0f}, static_cast<float>(i)) == i);
    }
    CHECK(profiles.acquire({1.0f, 1.0f, 1.0f}, 1000.0f) == 0);
    // A held profile still finds its number.
    CHECK(profiles.acquire({1.0f, 1.0f, 1.0f}, 3.0f) == 3);
}

TEST_CASE("subsurface scattering: the diffusion runs above the low quality, and only for a frame with a profile")
{
    re::subsurface_scattering_settings settings;
    CHECK(settings.enabled);
    CHECK(settings.quality == re::subsurface_scattering_level::medium);
    CHECK(re::subsurface_diffusion_active(settings, true));
    CHECK_FALSE(re::subsurface_diffusion_active(settings, false));
    settings.quality = re::subsurface_scattering_level::low;
    CHECK_FALSE(re::subsurface_diffusion_active(settings, true));
    settings.quality = re::subsurface_scattering_level::high;
    settings.enabled = false;
    CHECK_FALSE(re::subsurface_diffusion_active(settings, true));

    CHECK(re::subsurface_diffusion_taps(re::subsurface_scattering_level::low) == 0);
    CHECK(re::subsurface_diffusion_taps(re::subsurface_scattering_level::medium) == 11);
    CHECK(re::subsurface_diffusion_taps(re::subsurface_scattering_level::high) == 21);
}

TEST_CASE("subsurface scattering: the blur's block steps across, then down, and spans a unit by the projection")
{
    const core::math::mat4 projection = core::math::perspective_reversed(1.5707964f, 16.0f / 9.0f, 0.1f, 100.0f);
    const re::subsurface_blur_params horizontal = re::make_subsurface_blur_params(true, 11, projection, 720);
    CHECK(horizontal.direction.x == 1.0f);
    CHECK(horizontal.direction.y == 0.0f);
    CHECK(horizontal.direction.z == 1.0f);
    CHECK(horizontal.direction.w == 11.0f);
    // A 90 degree vertical field of view spans 2 units at depth 1 over the
    // image's height.
    CHECK(horizontal.lens.x == doctest::Approx(360.0f));

    const re::subsurface_blur_params vertical = re::make_subsurface_blur_params(false, 21, projection, 720);
    CHECK(vertical.direction.x == 0.0f);
    CHECK(vertical.direction.y == 1.0f);
    CHECK(vertical.direction.z == 0.0f);
    CHECK(vertical.direction.w == 21.0f);

    // The inverse projection turns a depth back into the view depth.
    const core::math::vec4 view =
        vertical.inverse_projection * (projection * core::math::vec4{0.0f, 0.0f, -5.0f, 1.0f});
    CHECK(-view.z / view.w == doctest::Approx(5.0f));
}

TEST_CASE("subsurface scattering: the post settings and their command line")
{
    re::post_process_settings post;
    core::settings_registry registry;
    re::register_post_settings(registry, post);
    CHECK(post.subsurface_scattering);
    CHECK(post.subsurface_scattering_quality == re::subsurface_scattering_level::medium);
    CHECK(registry.help_lines_for("post").find("--subsurface-scattering-quality <q>") != std::string::npos);

    const std::vector<const char*> args{"--subsurface-scattering", "off", "--subsurface-scattering-quality", "HIGH"};
    registry.apply_command_line(registry.parse_command_line(std::span<const char* const>{args}));
    CHECK_FALSE(post.subsurface_scattering);
    CHECK(post.subsurface_scattering_quality == re::subsurface_scattering_level::high);

    const std::map<std::string, std::string> environment{{"ALPHAENGINE_SUBSURFACE_SCATTERING_QUALITY", "low"}};
    registry.apply_environment(
        [&environment](const char* name) -> const char*
        {
            const auto it = environment.find(name);
            return it == environment.end() ? nullptr : it->second.c_str();
        });
    CHECK(post.subsurface_scattering_quality == re::subsurface_scattering_level::low);
    CHECK(std::string{re::subsurface_scattering_level_name(re::subsurface_scattering_level::medium)} == "medium");
}
