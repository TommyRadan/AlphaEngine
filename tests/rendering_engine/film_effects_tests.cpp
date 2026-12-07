// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <core/settings_registry.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/camera/orthographic_camera.hpp>
#include <rendering_engine/passes/post/film_effects.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/post_settings.hpp>
#include <rendering_engine/settings_registration.hpp>

namespace
{
    using rendering_engine::film_effects_block;
    using rendering_engine::lens_settings;
    using rendering_engine::post_settings;

    lens_settings every_effect()
    {
        lens_settings lens{};
        lens.chromatic_aberration = 0.01f;
        lens.vignette = 0.5f;
        lens.film_grain = 0.4f;
        lens.sharpen = 0.75f;
        return lens;
    }

    // The vignette's distance of uv from the centre, as the shader measures it.
    float vignette_distance(const film_effects_block& block, float u, float v)
    {
        return std::hypot((u - 0.5f) * block.vignette_scale_x, (v - 0.5f) * block.vignette_scale_y);
    }
} // namespace

TEST_CASE("film effects: a lens asks for none until an effect is above 0, and the post settings can refuse each")
{
    const post_settings post{};
    CHECK_FALSE(rendering_engine::film_effects_active(post, lens_settings{}));

    // Depth of field is not a film effect.
    lens_settings blurred{};
    blurred.depth_of_field = true;
    CHECK_FALSE(rendering_engine::film_effects_active(post, blurred));

    lens_settings lens{};
    lens.vignette = 0.2f;
    CHECK(rendering_engine::film_effects_active(post, lens));
    post_settings refused = post;
    refused.vignette.enabled = false;
    CHECK_FALSE(rendering_engine::film_effects_active(refused, lens));

    // With one effect refused, another the lens asks for still runs.
    lens.sharpen = 0.5f;
    CHECK(rendering_engine::film_effects_active(refused, lens));
    refused.sharpen.enabled = false;
    CHECK_FALSE(rendering_engine::film_effects_active(refused, lens));

    lens = lens_settings{};
    lens.chromatic_aberration = 0.002f;
    CHECK(rendering_engine::film_effects_active(post, lens));
    refused.chromatic_aberration.enabled = false;
    CHECK_FALSE(rendering_engine::film_effects_active(refused, lens));

    lens = lens_settings{};
    lens.film_grain = 0.1f;
    CHECK(rendering_engine::film_effects_active(post, lens));
    refused.film_grain.enabled = false;
    CHECK_FALSE(rendering_engine::film_effects_active(refused, lens));

    // A setting that is not a number asks for nothing.
    lens.film_grain = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(rendering_engine::film_effects_active(post, lens));
}

TEST_CASE("film effects: the block leaves every effect the lens does not ask for, or the settings refuse, at 0")
{
    const film_effects_block none =
        rendering_engine::make_film_effects_block(post_settings{}, lens_settings{}, 1920, 1080, 7);
    CHECK(none.aberration == 0.0f);
    CHECK(none.vignette == 0.0f);
    CHECK(none.grain == 0.0f);
    CHECK(none.sharpen == 0.0f);
    CHECK(none.grain_seed == 0);

    post_settings refused{};
    refused.chromatic_aberration.enabled = false;
    refused.film_grain.enabled = false;
    const film_effects_block some = rendering_engine::make_film_effects_block(refused, every_effect(), 1920, 1080, 7);
    CHECK(some.aberration == 0.0f);
    CHECK(some.aberration_samples == 0);
    CHECK(some.grain == 0.0f);
    CHECK(some.vignette == doctest::Approx(0.5f));
    CHECK(some.sharpen == doctest::Approx(0.75f));

    // An image without area draws nothing.
    const film_effects_block empty =
        rendering_engine::make_film_effects_block(post_settings{}, every_effect(), 1920, 0, 7);
    CHECK(empty.aberration == 0.0f);
    CHECK(empty.vignette == 0.0f);
    CHECK(empty.grain == 0.0f);
    CHECK(empty.sharpen == 0.0f);
}

TEST_CASE("film effects: red and blue part by the lens's aberration of the image's height at its corners")
{
    lens_settings lens{};
    lens.chromatic_aberration = 0.02f;
    for (const auto& [width, height] : std::vector<std::pair<uint32_t, uint32_t>>{{1920, 1080}, {640, 640}, {300, 900}})
    {
        CAPTURE(width);
        CAPTURE(height);
        const film_effects_block block =
            rendering_engine::make_film_effects_block(post_settings{}, lens, width, height, 0);
        // The red sample of the corner lies at centre + 0.5 (1 - m), the
        // blue at centre + 0.5 (1 + m), in uv along each axis: m apart.
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        const float gap_in_heights = std::hypot(block.aberration * aspect, block.aberration);
        CHECK(gap_in_heights == doctest::Approx(0.02f));
        CHECK(block.aberration_samples == 3);
    }

    // The samples and the aberration are held to their ranges.
    post_settings post{};
    post.chromatic_aberration.samples = 99;
    lens.chromatic_aberration = 1.0f;
    const film_effects_block wide = rendering_engine::make_film_effects_block(post, lens, 1000, 1000, 0);
    CHECK(wide.aberration_samples == rendering_engine::chromatic_aberration_settings::max_samples);
    CHECK(wide.aberration * std::sqrt(2.0f) == doctest::Approx(lens_settings::max_chromatic_aberration));
    post.chromatic_aberration.samples = 1;
    CHECK(rendering_engine::make_film_effects_block(post, lens, 1000, 1000, 0).aberration_samples ==
          rendering_engine::chromatic_aberration_settings::min_samples);
}

TEST_CASE("film effects: the vignette's corners lie at 1 for any roundness, its start at the smoothness")
{
    lens_settings lens{};
    lens.vignette = 0.8f;
    post_settings post{};
    for (const float roundness : {0.0f, 0.3f, 1.0f})
    {
        CAPTURE(roundness);
        post.vignette.roundness = roundness;
        const film_effects_block block = rendering_engine::make_film_effects_block(post, lens, 1600, 900, 0);
        CHECK(block.vignette == doctest::Approx(0.8f));
        CHECK(vignette_distance(block, 0.0f, 0.0f) == doctest::Approx(1.0f));
        CHECK(vignette_distance(block, 1.0f, 1.0f) == doctest::Approx(1.0f));
        CHECK(vignette_distance(block, 0.5f, 0.5f) == doctest::Approx(0.0f));
        CHECK(block.vignette_start == doctest::Approx(1.0f - post.vignette.smoothness));
        CHECK(block.vignette_inverse_width == doctest::Approx(1.0f / post.vignette.smoothness));
    }

    // Round: the middle of the left edge and the middle of the top edge lie
    // in proportion to their distance in pixels, 800 and 450.
    post.vignette.roundness = 1.0f;
    const film_effects_block round = rendering_engine::make_film_effects_block(post, lens, 1600, 900, 0);
    CHECK(vignette_distance(round, 0.0f, 0.5f) / vignette_distance(round, 0.5f, 0.0f) ==
          doctest::Approx(1600.0f / 900.0f));

    // The image's shape: both edges lie at the same distance.
    post.vignette.roundness = 0.0f;
    const film_effects_block shaped = rendering_engine::make_film_effects_block(post, lens, 1600, 900, 0);
    CHECK(vignette_distance(shaped, 0.0f, 0.5f) == doctest::Approx(vignette_distance(shaped, 0.5f, 0.0f)));

    // The smoothness is held above its least, so the width never divides by 0.
    post.vignette.smoothness = 0.0f;
    const film_effects_block sharp = rendering_engine::make_film_effects_block(post, lens, 1600, 900, 0);
    CHECK(sharp.vignette_inverse_width == doctest::Approx(1.0f / rendering_engine::vignette_settings::min_smoothness));
}

TEST_CASE("film effects: the grain's amplitude, size, response and seed, and the sharpening's strength and radius")
{
    lens_settings lens{};
    lens.film_grain = 1.0f;
    lens.sharpen = 1.0f;
    post_settings post{};
    post.film_grain.size = 2.0f;
    post.film_grain.response = 0.25f;
    post.sharpen.radius = 1.5f;
    const film_effects_block block = rendering_engine::make_film_effects_block(post, lens, 1280, 720, 0x1'0000'0005ULL);
    // Noise in [-0.5, 0.5] times the amplitude peaks at film_grain_peak.
    CHECK(0.5f * block.grain == doctest::Approx(rendering_engine::film_grain_peak));
    CHECK(block.grain_inverse_size == doctest::Approx(0.5f));
    CHECK(block.grain_response == doctest::Approx(0.25f));
    CHECK(block.grain_seed == 5);
    CHECK(block.sharpen == doctest::Approx(1.0f));
    CHECK(block.sharpen_radius == doctest::Approx(1.5f));

    // Each is held to its range.
    post.film_grain.size = 0.1f;
    post.film_grain.response = 3.0f;
    post.sharpen.radius = 10.0f;
    const film_effects_block held = rendering_engine::make_film_effects_block(post, lens, 1280, 720, 1);
    CHECK(held.grain_inverse_size == doctest::Approx(1.0f));
    CHECK(held.grain_response == doctest::Approx(1.0f));
    CHECK(held.sharpen_radius == doctest::Approx(rendering_engine::sharpen_settings::max_radius));
    post.film_grain.size = 100.0f;
    post.sharpen.radius = 0.0f;
    const film_effects_block other = rendering_engine::make_film_effects_block(post, lens, 1280, 720, 1);
    CHECK(other.grain_inverse_size == doctest::Approx(1.0f / rendering_engine::film_grain_settings::max_size));
    CHECK(other.sharpen_radius == doctest::Approx(rendering_engine::sharpen_settings::min_radius));

    // A new frame, a new grain.
    CHECK(rendering_engine::make_film_effects_block(post, lens, 1280, 720, 2).grain_seed != other.grain_seed);
}

TEST_CASE("film effects: a camera of either projection holds its film effects to their ranges")
{
    rendering_engine::orthographic_camera camera{};
    lens_settings lens = every_effect();
    camera.set_lens(lens);
    CHECK(camera.lens() == lens);

    lens_settings wild{};
    wild.chromatic_aberration = 1.0f;
    wild.vignette = 3.0f;
    wild.film_grain = -1.0f;
    wild.sharpen = 2.0f;
    camera.set_lens(wild);
    CHECK(camera.lens().chromatic_aberration == lens_settings::max_chromatic_aberration);
    CHECK(camera.lens().vignette == 1.0f);
    CHECK(camera.lens().film_grain == 0.0f);
    CHECK(camera.lens().sharpen == 1.0f);

    // A setting that is not a number keeps the one the camera had.
    camera.set_lens(lens);
    lens_settings broken = lens;
    broken.chromatic_aberration = std::numeric_limits<float>::quiet_NaN();
    broken.vignette = std::numeric_limits<float>::quiet_NaN();
    broken.film_grain = std::numeric_limits<float>::quiet_NaN();
    broken.sharpen = std::numeric_limits<float>::quiet_NaN();
    camera.set_lens(broken);
    CHECK(camera.lens() == lens);
}

TEST_CASE("film effects: the post settings and their command line")
{
    rendering_engine::post_process_settings post;
    core::settings_registry registry;
    rendering_engine::register_post_settings(registry, post);
    CHECK(post.chromatic_aberration);
    CHECK(post.chromatic_aberration_samples ==
          static_cast<unsigned int>(rendering_engine::chromatic_aberration_settings{}.samples));
    CHECK(post.vignette);
    CHECK(post.vignette_smoothness == doctest::Approx(rendering_engine::vignette_settings{}.smoothness));
    CHECK(post.vignette_roundness == doctest::Approx(rendering_engine::vignette_settings{}.roundness));
    CHECK(post.film_grain);
    CHECK(post.film_grain_size == doctest::Approx(rendering_engine::film_grain_settings{}.size));
    CHECK(post.film_grain_response == doctest::Approx(rendering_engine::film_grain_settings{}.response));
    CHECK(post.sharpen);
    CHECK(post.sharpen_radius == doctest::Approx(rendering_engine::sharpen_settings{}.radius));
    CHECK(registry.help_lines_for("post").find("--film-grain-size <px>") != std::string::npos);

    const std::vector<const char*> args{"--chromatic-aberration-samples",
                                        "8",
                                        "--vignette",
                                        "off",
                                        "--vignette-roundness",
                                        "0.25",
                                        "--film-grain-response",
                                        "0.5",
                                        "--sharpen-radius",
                                        "1.5"};
    registry.apply_command_line(registry.parse_command_line(std::span<const char* const>{args}));
    CHECK(post.chromatic_aberration_samples == 8);
    CHECK_FALSE(post.vignette);
    CHECK(post.vignette_roundness == doctest::Approx(0.25f));
    CHECK(post.film_grain_response == doctest::Approx(0.5f));
    CHECK(post.sharpen_radius == doctest::Approx(1.5f));

    const std::map<std::string, std::string> environment{{"ALPHAENGINE_SHARPEN", "off"},
                                                         {"ALPHAENGINE_FILM_GRAIN_SIZE", "3"},
                                                         {"ALPHAENGINE_VIGNETTE_SMOOTHNESS", "0.4"}};
    registry.apply_environment(
        [&environment](const char* name) -> const char*
        {
            const auto it = environment.find(name);
            return it == environment.end() ? nullptr : it->second.c_str();
        });
    CHECK_FALSE(post.sharpen);
    CHECK(post.film_grain_size == doctest::Approx(3.0f));
    CHECK(post.vignette_smoothness == doctest::Approx(0.4f));
}
