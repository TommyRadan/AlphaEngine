// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <limits>
#include <map>
#include <span>
#include <string>
#include <vector>

#include <core/settings_registry.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/passes/post/lens_flare.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/post_settings.hpp>
#include <rendering_engine/settings_registration.hpp>

namespace
{
    using rendering_engine::lens_flare_block;
    using rendering_engine::lens_flare_settings;
    using rendering_engine::lens_settings;
    using rendering_engine::post_settings;
} // namespace

TEST_CASE("lens flare: a lens asks for one above 0, and the post settings can refuse it")
{
    post_settings post{};
    lens_settings lens{};
    CHECK_FALSE(rendering_engine::lens_flare_active(post, lens));
    lens.lens_flare = 0.5f;
    CHECK(rendering_engine::lens_flare_active(post, lens));
    post.lens_flare.enabled = false;
    CHECK_FALSE(rendering_engine::lens_flare_active(post, lens));

    // A flare is not a film effect of the tonemap pass, nor is bloom a flare.
    post = post_settings{};
    post.bloom.enabled = true;
    CHECK_FALSE(rendering_engine::lens_flare_active(post, lens_settings{}));

    lens.lens_flare = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(rendering_engine::lens_flare_active(post, lens));
    CHECK(rendering_engine::lens_flare_strength(lens) == 0.0f);
}

TEST_CASE("lens flare: the block holds the settings to their ranges and carries the image's aspect")
{
    const lens_flare_settings defaults{};
    const lens_flare_block block = rendering_engine::make_lens_flare_block(defaults, 1920, 1080);
    CHECK(block.threshold == defaults.threshold);
    CHECK(block.ghost_count == defaults.ghost_count);
    CHECK(block.ghost_spacing == doctest::Approx(defaults.ghost_spacing));
    CHECK(block.halo_radius == doctest::Approx(defaults.halo_radius));
    CHECK(block.halo_strength == doctest::Approx(defaults.halo_strength));
    CHECK(block.dispersion == doctest::Approx(defaults.dispersion));
    CHECK(block.aspect == doctest::Approx(1920.0f / 1080.0f));

    lens_flare_settings wild{};
    wild.threshold = -1.0f;
    wild.ghost_count = 50;
    wild.ghost_spacing = 2.0f;
    wild.halo_radius = 5.0f;
    wild.halo_strength = 100.0f;
    wild.dispersion = 1.0f;
    const lens_flare_block held = rendering_engine::make_lens_flare_block(wild, 640, 0);
    CHECK(held.threshold == 0.0f);
    CHECK(held.ghost_count == lens_flare_settings::max_ghost_count);
    CHECK(held.ghost_spacing == 1.0f);
    CHECK(held.halo_radius == lens_flare_settings::max_halo_radius);
    CHECK(held.halo_strength == lens_flare_settings::max_halo_strength);
    CHECK(held.dispersion == lens_flare_settings::max_dispersion);
    CHECK(held.aspect == 1.0f);
    wild.ghost_count = -3;
    wild.threshold = 1000.0f;
    const lens_flare_block other = rendering_engine::make_lens_flare_block(wild, 640, 480);
    CHECK(other.ghost_count == 0);
    CHECK(other.threshold == lens_flare_settings::max_threshold);

    // Blocks compare by value, so a pass rewrites one only on a change.
    CHECK(rendering_engine::make_lens_flare_block(defaults, 1920, 1080) == block);
    CHECK_FALSE(rendering_engine::make_lens_flare_block(defaults, 1080, 1920) == block);
}

TEST_CASE("lens flare: a camera holds its flare to the lens's range, and the strength follows it")
{
    rendering_engine::perspective_camera camera{1.0f, 1.5f};
    lens_settings lens{};
    lens.lens_flare = 2.5f;
    camera.set_lens(lens);
    CHECK(camera.lens().lens_flare == 2.5f);
    CHECK(rendering_engine::lens_flare_strength(camera.lens()) == 2.5f);

    lens.lens_flare = 100.0f;
    camera.set_lens(lens);
    CHECK(camera.lens().lens_flare == lens_settings::max_lens_flare);
    lens.lens_flare = -1.0f;
    camera.set_lens(lens);
    CHECK(camera.lens().lens_flare == 0.0f);
    lens.lens_flare = 1.0f;
    camera.set_lens(lens);
    lens.lens_flare = std::numeric_limits<float>::quiet_NaN();
    camera.set_lens(lens);
    CHECK(camera.lens().lens_flare == 1.0f);

    // A lens set past the camera, straight on a proxy, is held when drawn.
    lens.lens_flare = 1000.0f;
    CHECK(rendering_engine::lens_flare_strength(lens) == lens_settings::max_lens_flare);
}

TEST_CASE("lens flare: the post settings and their command line")
{
    rendering_engine::post_process_settings post;
    core::settings_registry registry;
    rendering_engine::register_post_settings(registry, post);
    const lens_flare_settings defaults{};
    CHECK(post.lens_flare);
    CHECK(post.lens_flare_threshold == doctest::Approx(defaults.threshold));
    CHECK(post.lens_flare_ghosts == static_cast<unsigned int>(defaults.ghost_count));
    CHECK(post.lens_flare_ghost_spacing == doctest::Approx(defaults.ghost_spacing));
    CHECK(post.lens_flare_halo_radius == doctest::Approx(defaults.halo_radius));
    CHECK(post.lens_flare_halo_strength == doctest::Approx(defaults.halo_strength));
    CHECK(post.lens_flare_dispersion == doctest::Approx(defaults.dispersion));
    CHECK(registry.help_lines_for("post").find("--lens-flare-ghosts <n>") != std::string::npos);

    const std::vector<const char*> args{"--lens-flare",
                                        "off",
                                        "--lens-flare-ghosts",
                                        "6",
                                        "--lens-flare-halo-radius",
                                        "0.3",
                                        "--lens-flare-dispersion",
                                        "0.01"};
    registry.apply_command_line(registry.parse_command_line(std::span<const char* const>{args}));
    CHECK_FALSE(post.lens_flare);
    CHECK(post.lens_flare_ghosts == 6);
    CHECK(post.lens_flare_halo_radius == doctest::Approx(0.3f));
    CHECK(post.lens_flare_dispersion == doctest::Approx(0.01f));

    const std::map<std::string, std::string> environment{{"ALPHAENGINE_LENS_FLARE", "on"},
                                                         {"ALPHAENGINE_LENS_FLARE_THRESHOLD", "1.5"},
                                                         {"ALPHAENGINE_LENS_FLARE_HALO_STRENGTH", "2"}};
    registry.apply_environment(
        [&environment](const char* name) -> const char*
        {
            const auto it = environment.find(name);
            return it == environment.end() ? nullptr : it->second.c_str();
        });
    CHECK(post.lens_flare);
    CHECK(post.lens_flare_threshold == doctest::Approx(1.5f));
    CHECK(post.lens_flare_halo_strength == doctest::Approx(2.0f));
}
