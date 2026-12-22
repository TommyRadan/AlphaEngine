// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/mat4.hpp>
#include <core/settings_registry.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/passes/post/depth_of_field.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/post_settings.hpp>
#include <rendering_engine/settings_registration.hpp>

namespace
{
    using rendering_engine::bokeh_tap;
    using rendering_engine::depth_of_field_settings;
    using rendering_engine::lens_settings;

    constexpr float field_of_view = core::math::pi / 3.0f;
    constexpr float near_clip = 0.1f;
    constexpr float far_clip = 500.0f;

    core::math::mat4 camera_projection()
    {
        return core::math::perspective_reversed(field_of_view, 16.0f / 9.0f, near_clip, far_clip);
    }

    lens_settings portrait_lens()
    {
        lens_settings lens{};
        lens.depth_of_field = true;
        lens.focus_distance = 5.0f;
        lens.aperture = 2.0f;
        lens.focal_length = 50.0f;
        return lens;
    }

    float length(const bokeh_tap& tap)
    {
        return std::hypot(tap.x, tap.y);
    }
} // namespace

TEST_CASE("depth of field: the circle of confusion is the thin lens's on the sensor the field of view frames")
{
    const lens_settings lens = portrait_lens();
    constexpr uint32_t height = 1080;
    const rendering_engine::circle_of_confusion circle =
        rendering_engine::depth_of_field_circle(lens, camera_projection(), height);

    // The thin lens: a point at z spreads over c = f^2 / (N (S - f)) |z - S| / z on a sensor of height
    // 2 f tan(fov / 2), which the image's height spans.
    const float f = lens.focal_length / 1000.0f;
    const float sensor = 2.0f * f * std::tan(field_of_view / 2.0f);
    auto thin_lens = [&](float z)
    {
        const float diameter =
            f * f / (lens.aperture * (lens.focus_distance - f)) * std::abs(z - lens.focus_distance) / z;
        return 0.5f * diameter / sensor * static_cast<float>(height);
    };

    CHECK(circle.focus_distance == doctest::Approx(lens.focus_distance));
    CHECK(circle.radius(lens.focus_distance) == doctest::Approx(0.0f));
    for (const float z : {0.5f, 1.0f, 2.5f, 4.0f, 6.0f, 10.0f, 100.0f})
    {
        CAPTURE(z);
        const float radius = circle.radius(z);
        CHECK(std::abs(radius) == doctest::Approx(thin_lens(z)).epsilon(1e-4));
        // Near the camera the blur is the near field's, negative; beyond the focus the far field's.
        CHECK((radius < 0.0f) == (z < lens.focus_distance));
    }
    // At infinity the far field's blur reaches the scale and no further.
    CHECK(circle.radius(1.0e9f) == doctest::Approx(circle.scale));
    CHECK(circle.radius(2.0f * lens.focus_distance) == doctest::Approx(0.5f * circle.scale));

    // A wider aperture (a smaller f-number) and a longer lens blur more; a farther focus less.
    lens_settings wide = lens;
    wide.aperture = 1.0f;
    CHECK(rendering_engine::depth_of_field_circle(wide, camera_projection(), height).scale ==
          doctest::Approx(2.0f * circle.scale));
    lens_settings longer = lens;
    longer.focal_length = 100.0f;
    CHECK(rendering_engine::depth_of_field_circle(longer, camera_projection(), height).scale > circle.scale);
    lens_settings farther = lens;
    farther.focus_distance = 50.0f;
    CHECK(rendering_engine::depth_of_field_circle(farther, camera_projection(), height).scale < circle.scale);
}

TEST_CASE("depth of field: a focus inside the focal length is held beyond it")
{
    lens_settings lens = portrait_lens();
    lens.focal_length = 200.0f;
    lens.focus_distance = 0.05f;
    const rendering_engine::circle_of_confusion circle =
        rendering_engine::depth_of_field_circle(lens, camera_projection(), 1080);
    CHECK(circle.focus_distance > 0.2f);
    CHECK(std::isfinite(circle.scale));
    CHECK(circle.scale > 0.0f);
}

TEST_CASE("depth of field: the view depth of a window depth inverts the perspective")
{
    const core::math::mat4 projection = camera_projection();
    for (const float depth : {near_clip, 0.5f, 1.0f, 5.0f, 42.0f, far_clip})
    {
        CAPTURE(depth);
        // The point depth units ahead of the camera, which looks down -z.
        const float* m = projection.data();
        const float clip_z = (m[10] * -depth) + m[14];
        const float clip_w = (m[11] * -depth) + m[15];
        const float window = clip_z / clip_w;
        CHECK(rendering_engine::depth_of_field_view_depth(projection, window) == doctest::Approx(depth).epsilon(1e-3));
    }
    CHECK(rendering_engine::depth_of_field_view_depth(projection, 1.0f) == doctest::Approx(near_clip));
    CHECK(rendering_engine::depth_of_field_view_depth(projection, 0.0f) == doctest::Approx(far_clip).epsilon(1e-3));
}

TEST_CASE("depth of field: the view depth of a background with no far plane is finite and past every surface")
{
    const core::math::mat4 projection =
        core::math::perspective_reversed_infinite(field_of_view, 16.0f / 9.0f, near_clip);
    CHECK(rendering_engine::depth_of_field_view_depth(projection, near_clip / 1000.0f) ==
          doctest::Approx(1000.0f).epsilon(1e-3));
    const float background = rendering_engine::depth_of_field_view_depth(projection, 0.0f);
    CHECK(std::isfinite(background));
    CHECK(background > 1.0e6f);
}

TEST_CASE("depth of field: only a perspective camera whose lens asks draws it, while the renderer allows it")
{
    const core::math::mat4 perspective = camera_projection();
    const core::math::mat4 orthographic = core::math::ortho_reversed(-4.0f, 4.0f, -2.0f, 2.0f, 0.1f, 100.0f);
    CHECK(rendering_engine::depth_of_field_perspective(perspective));
    CHECK_FALSE(rendering_engine::depth_of_field_perspective(orthographic));
    CHECK_FALSE(rendering_engine::depth_of_field_perspective(core::math::mat4{}));

    const depth_of_field_settings settings{};
    CHECK(settings.enabled);
    const lens_settings lens = portrait_lens();
    CHECK(rendering_engine::depth_of_field_active(settings, lens, perspective));
    CHECK_FALSE(rendering_engine::depth_of_field_active(settings, lens, orthographic));
    CHECK_FALSE(rendering_engine::depth_of_field_active(settings, lens_settings{}, perspective));

    depth_of_field_settings off = settings;
    off.enabled = false;
    CHECK_FALSE(rendering_engine::depth_of_field_active(off, lens, perspective));
}

TEST_CASE("depth of field: each quality's kernel, its rings and its centre")
{
    using rendering_engine::depth_of_field_quality;
    CHECK(rendering_engine::depth_of_field_rings_for(depth_of_field_quality::low) == 2);
    CHECK(rendering_engine::depth_of_field_rings_for(depth_of_field_quality::medium) == 3);
    CHECK(rendering_engine::depth_of_field_rings_for(depth_of_field_quality::high) == 4);
    CHECK(rendering_engine::depth_of_field_tap_count(2) == 25);
    CHECK(rendering_engine::depth_of_field_tap_count(3) == 49);
    CHECK(rendering_engine::depth_of_field_max_taps == 81);

    for (uint32_t rings = 1; rings <= rendering_engine::depth_of_field_max_rings; ++rings)
    {
        CAPTURE(rings);
        const std::vector<bokeh_tap> kernel = rendering_engine::bokeh_kernel(rings, 0, 0.0f);
        REQUIRE(kernel.size() == rendering_engine::depth_of_field_tap_count(rings));
        CHECK(kernel.front() == bokeh_tap{});

        // A disc: every tap sits at its ring's radius, the rings evenly spaced out to the edge, and the kernel
        // balances about its centre.
        float sum_x = 0.0f;
        float sum_y = 0.0f;
        std::map<int, std::size_t> per_ring;
        for (std::size_t i = 1; i < kernel.size(); ++i)
        {
            const bokeh_tap& tap = kernel[i];
            CHECK(length(tap) == doctest::Approx(tap.radius));
            const int ring = static_cast<int>(std::lround(tap.radius * static_cast<float>(rings)));
            CHECK(tap.radius == doctest::Approx(static_cast<float>(ring) / static_cast<float>(rings)));
            ++per_ring[ring];
            sum_x += tap.x;
            sum_y += tap.y;
        }
        CHECK(sum_x == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(sum_y == doctest::Approx(0.0f).epsilon(1e-4));
        for (const auto& [ring, count] : per_ring)
        {
            CHECK(count == static_cast<std::size_t>(8 * ring));
        }
    }

    // Out-of-range ring counts are held to what the parameter block holds.
    CHECK(rendering_engine::bokeh_kernel(0, 0, 0.0f).size() == rendering_engine::depth_of_field_tap_count(1));
    CHECK(rendering_engine::bokeh_kernel(9, 0, 0.0f).size() == rendering_engine::depth_of_field_max_taps);
}

TEST_CASE("depth of field: the aperture's polygon, from its corners to the middle of its edges")
{
    CHECK(rendering_engine::bokeh_edge_distance(0.7f, 0, 0.0f) == 1.0f);
    CHECK(rendering_engine::bokeh_edge_distance(0.7f, 2, 0.0f) == 1.0f);

    const float sector = core::math::two_pi / 6.0f;
    CHECK(rendering_engine::bokeh_edge_distance(0.0f, 6, 0.0f) == doctest::Approx(1.0f));
    CHECK(rendering_engine::bokeh_edge_distance(sector, 6, 0.0f) == doctest::Approx(1.0f));
    CHECK(rendering_engine::bokeh_edge_distance(0.5f * sector, 6, 0.0f) == doctest::Approx(std::cos(0.5f * sector)));
    CHECK(rendering_engine::bokeh_edge_distance(-0.5f * sector, 6, 0.0f) == doctest::Approx(std::cos(0.5f * sector)));
    // The rotation turns the corners with it.
    CHECK(rendering_engine::bokeh_edge_distance(0.3f, 6, 0.3f) == doctest::Approx(1.0f));
    CHECK(rendering_engine::bokeh_edge_distance(0.3f + (0.5f * sector), 6, 0.3f) ==
          doctest::Approx(std::cos(0.5f * sector)));
}

TEST_CASE("depth of field: a polygonal kernel stays inside its polygon, mirrored through its centre")
{
    for (const int32_t blades : {3, 5, 6, 8})
    {
        CAPTURE(blades);
        const float rotation = 0.2f;
        const std::vector<bokeh_tap> kernel = rendering_engine::bokeh_kernel(4, blades, rotation);
        const float inscribed = std::cos(core::math::pi / static_cast<float>(blades));
        for (std::size_t i = 1; i < kernel.size(); ++i)
        {
            const bokeh_tap& tap = kernel[i];
            CHECK(length(tap) <= tap.radius + 1e-5f);
            CHECK(length(tap) >= (tap.radius * inscribed) - 1e-5f);
            // Mirrored back into the aperture's frame (y up), the tap lies on the polygon at its radius.
            const float angle = std::atan2(tap.y, -tap.x);
            CHECK(length(tap) ==
                  doctest::Approx(tap.radius * rendering_engine::bokeh_edge_distance(angle, blades, rotation)));
        }
    }

    // A triangle with a corner on the image's +x axis: the blur of a point points that corner right, so the
    // kernel, which looks from the pixel toward the points that blur over it, reaches its corner to the left
    // and only the opposite edge's distance to the right.
    const std::vector<bokeh_tap> triangle = rendering_engine::bokeh_kernel(4, 3, 0.0f);
    const auto [left, right] = std::minmax_element(
        triangle.begin(), triangle.end(), [](const bokeh_tap& a, const bokeh_tap& b) { return a.x < b.x; });
    CHECK(left->x == doctest::Approx(-1.0f));
    CHECK(right->x == doctest::Approx(0.5f));
}

TEST_CASE("depth of field: the near field's reach in tiles")
{
    CHECK(rendering_engine::depth_of_field_tile_reach(0.0f) == 1);
    CHECK(rendering_engine::depth_of_field_tile_reach(4.0f) == 1);
    CHECK(rendering_engine::depth_of_field_tile_reach(4.5f) == 2);
    CHECK(rendering_engine::depth_of_field_tile_reach(21.6f) == 6);
    CHECK(rendering_engine::depth_of_field_tile_reach(1.0e6f) == rendering_engine::depth_of_field_max_tile_reach);
}

TEST_CASE("depth of field: a frame's plan in half-resolution pixels and its parameter block")
{
    const core::math::mat4 projection = camera_projection();
    const lens_settings lens = portrait_lens();
    depth_of_field_settings settings{};
    settings.quality = rendering_engine::depth_of_field_quality::low;
    settings.max_radius = 0.02f;

    const rendering_engine::depth_of_field_frame frame =
        rendering_engine::plan_depth_of_field(settings, lens, projection, 1080);
    const rendering_engine::circle_of_confusion full = rendering_engine::depth_of_field_circle(lens, projection, 1080);
    CHECK(frame.circle.scale == doctest::Approx(0.5f * full.scale));
    CHECK(frame.circle.focus_distance == doctest::Approx(full.focus_distance));
    CHECK(frame.max_radius == doctest::Approx(0.02f * 1080.0f * 0.5f));
    CHECK(frame.kernel.size() == 25);
    CHECK(frame.tile_reach == rendering_engine::depth_of_field_tile_reach(frame.max_radius));
    CHECK(frame.depth_scale / (1.0f + frame.depth_offset) == doctest::Approx(near_clip));

    const auto params = rendering_engine::pack_depth_of_field_params(frame);
    CHECK(params.size() == 4 * (2 + rendering_engine::depth_of_field_max_taps));
    CHECK(params[0] == frame.circle.scale);
    CHECK(params[1] == frame.circle.focus_distance);
    CHECK(params[2] == frame.max_radius);
    CHECK(params[3] == 25.0f);
    CHECK(params[4] == frame.depth_offset);
    CHECK(params[5] == frame.depth_scale);
    CHECK(params[6] == static_cast<float>(frame.tile_reach));
    CHECK(params[7] == 0.0f);
    for (std::size_t i = 0; i < frame.kernel.size(); ++i)
    {
        CAPTURE(i);
        CHECK(params[8 + (4 * i)] == frame.kernel[i].x);
        CHECK(params[8 + (4 * i) + 1] == frame.kernel[i].y);
        CHECK(params[8 + (4 * i) + 2] == frame.kernel[i].radius);
        CHECK(params[8 + (4 * i) + 3] == 0.0f);
    }
    // The table past the kernel stays zero.
    CHECK(std::all_of(params.begin() + 8 + (4 * 25), params.end(), [](float value) { return value == 0.0f; }));

    // The largest radius is held to what the pass draws.
    settings.max_radius = 1.0f;
    CHECK(rendering_engine::plan_depth_of_field(settings, lens, projection, 1000).max_radius ==
          doctest::Approx(depth_of_field_settings::max_max_radius * 500.0f));
    settings.max_radius = 0.0f;
    CHECK(rendering_engine::plan_depth_of_field(settings, lens, projection, 1000).max_radius ==
          doctest::Approx(depth_of_field_settings::min_max_radius * 500.0f));
}

TEST_CASE("depth of field: a camera holds its lens to the lens's range")
{
    rendering_engine::perspective_camera camera{1.0f, 1.5f};
    CHECK(camera.lens() == lens_settings{});
    CHECK_FALSE(camera.lens().depth_of_field);

    lens_settings lens = portrait_lens();
    lens.blade_count = 6;
    lens.blade_rotation = 0.4f;
    camera.set_lens(lens);
    CHECK(camera.lens() == lens);

    lens_settings wild{};
    wild.depth_of_field = true;
    wild.focus_distance = -3.0f;
    wild.aperture = 0.1f;
    wild.focal_length = 5000.0f;
    wild.blade_count = 40;
    wild.blade_rotation = 1.0f;
    camera.set_lens(wild);
    CHECK(camera.lens().focus_distance == lens_settings::min_focus_distance);
    CHECK(camera.lens().aperture == lens_settings::min_aperture);
    CHECK(camera.lens().focal_length == lens_settings::max_focal_length);
    CHECK(camera.lens().blade_count == lens_settings::max_blade_count);
    wild.blade_count = -2;
    wild.aperture = 100.0f;
    camera.set_lens(wild);
    CHECK(camera.lens().blade_count == 0);
    CHECK(camera.lens().aperture == lens_settings::max_aperture);

    // A setting that is not a number keeps the one the camera had.
    camera.set_lens(lens);
    lens_settings broken = lens;
    broken.focus_distance = std::numeric_limits<float>::quiet_NaN();
    broken.aperture = std::numeric_limits<float>::quiet_NaN();
    broken.blade_rotation = std::numeric_limits<float>::infinity();
    broken.focal_length = 35.0f;
    camera.set_lens(broken);
    CHECK(camera.lens().focus_distance == lens.focus_distance);
    CHECK(camera.lens().aperture == lens.aperture);
    CHECK(camera.lens().blade_rotation == lens.blade_rotation);
    CHECK(camera.lens().focal_length == 35.0f);
}

TEST_CASE("depth of field: the post settings and their command line")
{
    rendering_engine::post_process_settings post;
    core::settings_registry registry;
    rendering_engine::register_post_settings(registry, post);
    CHECK(post.depth_of_field);
    CHECK(post.depth_of_field_quality == rendering_engine::depth_of_field_level::medium);
    CHECK(post.depth_of_field_max_radius == doctest::Approx(depth_of_field_settings{}.max_radius));
    CHECK(registry.help_lines_for("post").find("--depth-of-field-quality <q>") != std::string::npos);

    const std::vector<const char*> args{
        "--depth-of-field", "off", "--depth-of-field-quality", "HIGH", "--depth-of-field-max-radius", "0.03"};
    registry.apply_command_line(registry.parse_command_line(std::span<const char* const>{args}));
    CHECK_FALSE(post.depth_of_field);
    CHECK(post.depth_of_field_quality == rendering_engine::depth_of_field_level::high);
    CHECK(post.depth_of_field_max_radius == doctest::Approx(0.03f));

    const std::map<std::string, std::string> environment{{"ALPHAENGINE_DEPTH_OF_FIELD_QUALITY", "low"},
                                                         {"ALPHAENGINE_DEPTH_OF_FIELD", "on"}};
    registry.apply_environment(
        [&environment](const char* name) -> const char*
        {
            const auto it = environment.find(name);
            return it == environment.end() ? nullptr : it->second.c_str();
        });
    CHECK(post.depth_of_field);
    CHECK(post.depth_of_field_quality == rendering_engine::depth_of_field_level::low);
    CHECK(std::string{rendering_engine::depth_of_field_level_name(rendering_engine::depth_of_field_level::high)} ==
          "high");
}
