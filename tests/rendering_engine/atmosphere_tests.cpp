// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>

#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/passes/aerial_perspective_pass.hpp>

namespace math = core::math;
using rendering_engine::atmosphere_model;
using rendering_engine::atmosphere_settings;

namespace
{
    // Building the tables takes a moment, so the tests share one model of
    // the default (Earth) atmosphere.
    const atmosphere_model& earth()
    {
        static const atmosphere_model model{atmosphere_settings{}};
        return model;
    }

    math::vec3 sun_at_elevation(float degrees)
    {
        const float radians = degrees * math::pi / 180.0f;
        return {std::cos(radians), 0.0f, std::sin(radians)};
    }

    float luminance(const math::vec3& c)
    {
        return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    }
} // namespace

TEST_CASE("atmosphere: the zenith transmittance at the ground is the air's optical depth")
{
    const atmosphere_settings s{};
    const atmosphere_model& model = earth();
    // Straight up from the ground, each constituent's optical depth is its
    // density integrated over the height: an exponential's scale height,
    // and the ozone tent's half-width.
    const float h = s.atmosphere_height;
    const math::vec3 rayleigh =
        s.rayleigh_scattering * (s.rayleigh_scale_height * (1.0f - std::exp(-h / s.rayleigh_scale_height)));
    const float mie =
        (s.mie_scattering + s.mie_absorption) * s.mie_scale_height * (1.0f - std::exp(-h / s.mie_scale_height));
    const math::vec3 ozone = s.ozone_absorption * s.ozone_width;
    const math::vec3 depth = rayleigh + math::vec3{mie} + ozone;
    const math::vec3 expected{std::exp(-depth.x), std::exp(-depth.y), std::exp(-depth.z)};

    const math::vec3 table = model.transmittance(model.bottom(), 1.0f);
    CHECK(table.x == doctest::Approx(expected.x).epsilon(0.01));
    CHECK(table.y == doctest::Approx(expected.y).epsilon(0.01));
    CHECK(table.z == doctest::Approx(expected.z).epsilon(0.01));
    // From the top of the atmosphere nothing is left to cross.
    const math::vec3 above = model.transmittance(model.top(), 1.0f);
    CHECK(above.x == doctest::Approx(1.0f));
    CHECK(above.z == doctest::Approx(1.0f));
}

TEST_CASE("atmosphere: the transmittance table's coordinates map back to the radius and angle")
{
    const atmosphere_model& model = earth();
    const float radii[] = {model.bottom() + 0.01f, model.bottom() + 1.5f, model.bottom() + 30.0f, model.top() - 0.5f};
    const float cosines[] = {1.0f, 0.6f, 0.1f, 0.0f, -0.05f};
    for (const float r : radii)
    {
        for (const float mu : cosines)
        {
            // A ray below the horizon toward the ground has no table entry.
            if (rendering_engine::ray_meets_ground(r, mu, model.bottom()))
            {
                continue;
            }
            const math::vec2 uv = rendering_engine::transmittance_uv_from_params(r, mu, model.bottom(), model.top());
            const math::vec2 back = rendering_engine::transmittance_params_from_uv(uv, model.bottom(), model.top());
            CHECK(back.x == doctest::Approx(r).epsilon(1e-4));
            CHECK(back.y == doctest::Approx(mu).epsilon(1e-3));
        }
    }
}

TEST_CASE("atmosphere: the sky-view table's coordinates map back to the view's angles")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.2f;
    const float zenith_cosines[] = {0.95f, 0.5f, 0.05f, -0.3f, -0.9f};
    const float light_cosines[] = {1.0f, 0.3f, -0.4f, -1.0f};
    for (const float view_cos : zenith_cosines)
    {
        for (const float light_cos : light_cosines)
        {
            const bool ground = rendering_engine::ray_meets_ground(r, view_cos, model.bottom());
            const math::vec2 uv =
                rendering_engine::sky_view_uv_from_params(ground, view_cos, light_cos, r, model.bottom());
            const math::vec2 back = rendering_engine::sky_view_params_from_uv(uv, r, model.bottom());
            CHECK(back.x == doctest::Approx(view_cos).epsilon(1e-3));
            CHECK(back.y == doctest::Approx(light_cos).epsilon(1e-3));
        }
    }
}

TEST_CASE("atmosphere: the sun reddens and dims toward the horizon and is gone below it")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.001f;
    const math::vec3 noon = model.sun_transmittance(r, sun_at_elevation(60.0f).z);
    const math::vec3 low = model.sun_transmittance(r, sun_at_elevation(3.0f).z);
    CHECK(luminance(low) < luminance(noon));
    // Blue is scattered out of a long path far more than red.
    CHECK(low.x / low.z > noon.x / noon.z);
    CHECK(low.x > low.y);
    CHECK(low.y > low.z);
    const math::vec3 night = model.sun_transmittance(r, sun_at_elevation(-5.0f).z);
    CHECK(night.x == 0.0f);
    CHECK(night.z == 0.0f);
}

TEST_CASE("atmosphere: a clear noon sky is blue and brightest around the sun")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.001f;
    const math::vec3 sun = sun_at_elevation(45.0f);
    const math::vec3 illuminance{1.0f, 1.0f, 1.0f};
    const math::vec3 zenith = model.sky_radiance(r, math::vec3{0.0f, 0.0f, 1.0f}, sun, illuminance);
    CHECK(zenith.z > zenith.y);
    CHECK(zenith.y > zenith.x);
    // The Mie forward lobe brightens the sky around the sun over the sky
    // opposite it, at the same height.
    const math::vec3 toward = model.sky_radiance(r, math::normalize(math::vec3{1.0f, 0.0f, 0.9f}), sun, illuminance);
    const math::vec3 away = model.sky_radiance(r, math::normalize(math::vec3{-1.0f, 0.0f, 0.9f}), sun, illuminance);
    CHECK(luminance(toward) > luminance(away));
    // The radiance scales with the sun's illuminance.
    const math::vec3 doubled = model.sky_radiance(r, math::vec3{0.0f, 0.0f, 1.0f}, sun, illuminance * 2.0f);
    CHECK(doubled.z == doctest::Approx(zenith.z * 2.0f).epsilon(1e-4));
}

TEST_CASE("atmosphere: the sky darkens as the sun sets and is dark at night")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.001f;
    const math::vec3 up{0.0f, 0.0f, 1.0f};
    const math::vec3 illuminance{1.0f, 1.0f, 1.0f};
    const float noon = luminance(model.sky_radiance(r, up, sun_at_elevation(60.0f), illuminance));
    const float dusk = luminance(model.sky_radiance(r, up, sun_at_elevation(2.0f), illuminance));
    const float night = luminance(model.sky_radiance(r, up, sun_at_elevation(-20.0f), illuminance));
    CHECK(noon > dusk);
    CHECK(dusk > night);
    CHECK(night < noon * 0.01f);
}

TEST_CASE("atmosphere: multiple scattering adds light to the single-scattered sky")
{
    const atmosphere_model& model = earth();
    // The table holds a positive, finite amount of light at every entry.
    const auto texels = model.multiple_scattering_texels();
    REQUIRE(texels.size() == static_cast<std::size_t>(atmosphere_model::multiple_scattering_size) *
                                 atmosphere_model::multiple_scattering_size * 4);
    for (std::size_t i = 0; i < texels.size(); ++i)
    {
        CHECK(std::isfinite(texels[i]));
        CHECK(texels[i] >= 0.0f);
    }
    // More of it with the sun high than with the sun under the horizon.
    const float r = model.bottom() + 0.5f;
    CHECK(luminance(model.multiple_scattering(r, 0.8f)) > luminance(model.multiple_scattering(r, -0.5f)));
}

TEST_CASE("atmosphere: the environment's faces hold the sky toward their texels")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.001f;
    const math::vec3 sun = sun_at_elevation(30.0f);
    const math::vec3 illuminance{2.0f, 2.0f, 2.0f};
    const uint32_t size = 4;
    const auto faces = model.environment_faces(r, sun, illuminance, size);
    // Texel (1, 2) of the +Z face (index 4) holds the sky toward its centre.
    const float u = 1.5f / size;
    const float v = 2.5f / size;
    const math::vec3 dir = math::normalize(rendering_engine::cube_face_direction(4, u, v));
    const math::vec3 expected = model.sky_radiance(r, dir, sun, illuminance);
    const float* texel = &faces[4][(2 * size + 1) * 4];
    CHECK(texel[0] == doctest::Approx(expected.x));
    CHECK(texel[1] == doctest::Approx(expected.y));
    CHECK(texel[2] == doctest::Approx(expected.z));
    CHECK(texel[3] == 1.0f);
}

TEST_CASE("atmosphere: a view's directional lights are coloured by the transmittance toward them")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.001f;

    rendering_engine::light_proxy sun{};
    sun.type = rendering_engine::light_type::directional;
    sun.color = math::vec3{1.0f, 0.9f, 0.8f};
    sun.intensity = 3.0f;
    sun.direction = -sun_at_elevation(10.0f);
    rendering_engine::light_proxy moon = sun;
    moon.direction = -sun_at_elevation(-30.0f);

    rendering_engine::view_lights lights{};
    lights.directional = {&sun, &moon};

    const rendering_engine::atmosphere_sun from_lights = rendering_engine::atmosphere_sun_of(lights.directional);
    CHECK(from_lights.present);
    CHECK(math::length(from_lights.direction - sun_at_elevation(10.0f)) == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(from_lights.illuminance.x == doctest::Approx(3.0f));

    rendering_engine::attenuate_directional_lights(model, r, lights);
    REQUIRE(lights.directional.size() == 2);
    CHECK(lights.directional[0] != &sun);
    const math::vec3 t = model.sun_transmittance(r, sun_at_elevation(10.0f).z);
    CHECK(lights.directional[0]->color.x == doctest::Approx(1.0f * t.x));
    CHECK(lights.directional[0]->color.z == doctest::Approx(0.8f * t.z));
    CHECK(lights.directional[0]->intensity == 3.0f);
    // A light below the horizon is put out; the originals are untouched.
    CHECK(lights.directional[1]->color.x == 0.0f);
    CHECK(sun.color.x == 1.0f);

    lights.clear();
    CHECK(lights.attenuated.empty());
    CHECK_FALSE(rendering_engine::atmosphere_sun_of(lights.directional).present);
}

TEST_CASE("atmosphere: the view radius follows the camera's height above the ground")
{
    atmosphere_settings s{};
    s.ground_height = 10.0f;
    CHECK(rendering_engine::atmosphere_view_radius(s, 510.0f) == doctest::Approx(s.planet_radius + 0.5f));
    // Below the ground the camera is held a metre above it, and above the
    // atmosphere at its top.
    CHECK(rendering_engine::atmosphere_view_radius(s, -100.0f) == doctest::Approx(s.planet_radius + 0.001f));
    CHECK(rendering_engine::atmosphere_view_radius(s, 1.0e9f) ==
          doctest::Approx(s.planet_radius + s.atmosphere_height));

    atmosphere_settings other = s;
    CHECK(other == s);
    other.mie_anisotropy = 0.7f;
    CHECK_FALSE(other == s);
    other = s;
    other.aerial_perspective = false;
    CHECK_FALSE(other == s);
    other = s;
    other.aerial_perspective_distance = 20.0f;
    CHECK_FALSE(other == s);
}

TEST_CASE("atmosphere: along a ray that hits nothing the aerial perspective is the sky's march")
{
    const atmosphere_model& model = earth();
    const atmosphere_settings s{};
    const math::vec3 light{4.0f, 5.0f, 6.0f};
    const float heights[] = {0.002f, 2.0f, 8.0f};
    const float sun_elevations[] = {60.0f, 5.0f, -4.0f};
    const float view_elevations[] = {0.5f, 5.0f, 30.0f, 90.0f};
    for (const float height : heights)
    {
        const float r = model.bottom() + height;
        const auto range = rendering_engine::aerial_perspective_range_of(s, r);
        for (const float sun_elevation : sun_elevations)
        {
            const math::vec3 sun = sun_at_elevation(sun_elevation);
            for (const float elevation : view_elevations)
            {
                CAPTURE(height);
                CAPTURE(sun_elevation);
                CAPTURE(elevation);
                const math::vec3 along = sun_at_elevation(elevation);
                const math::vec3 view{along.x * 0.6f, along.x * 0.8f, along.z};
                const math::vec3 sky = model.sky_radiance(r, view, sun, light);
                const math::vec3 table = model.transmittance(r, view.z);

                // The march to a point past the atmosphere is the sky's own.
                const auto air = model.aerial_perspective(r, view, sun, light, 1.0e5f);
                CHECK(air.in_scattering == sky);
                CHECK(std::abs(air.transmittance.x - table.x) < 0.015f);
                CHECK(std::abs(air.transmittance.z - table.z) < 0.015f);

                // So is the volume's last slice, which its own steps reach.
                const auto column = model.march_aerial_perspective(r, view, sun, light, range);
                const auto end = rendering_engine::sample_aerial_perspective(column, 1.0e5f, range);
                CHECK(end.in_scattering.x == doctest::Approx(sky.x).epsilon(0.05));
                CHECK(end.in_scattering.y == doctest::Approx(sky.y).epsilon(0.05));
                CHECK(end.in_scattering.z == doctest::Approx(sky.z).epsilon(0.05));
                CHECK(std::abs(end.transmittance.x - table.x) < 0.005f);
                CHECK(std::abs(end.transmittance.z - table.z) < 0.005f);
            }
        }
    }
}

TEST_CASE("atmosphere: at zero distance the aerial perspective leaves a surface as it is")
{
    const atmosphere_model& model = earth();
    const float r = model.bottom() + 0.5f;
    const math::vec3 view = sun_at_elevation(-3.0f);
    const math::vec3 sun = sun_at_elevation(40.0f);
    const math::vec3 surface{0.25f, 0.5f, 0.125f};
    CHECK(model.aerial_perspective(r, view, sun, math::vec3{10.0f}, 0.0f).apply(surface) == surface);

    const auto range = rendering_engine::aerial_perspective_range_of(atmosphere_settings{}, r);
    const auto column = model.march_aerial_perspective(r, view, sun, math::vec3{10.0f}, range);
    CHECK(rendering_engine::sample_aerial_perspective(column, 0.0f, range).apply(surface) == surface);
    // A surface at arm's length keeps its colour to a few parts in a million.
    const math::vec3 near_surface = rendering_engine::sample_aerial_perspective(column, 0.001f, range).apply(surface);
    CHECK(near_surface.x == doctest::Approx(surface.x).epsilon(1e-3));
    CHECK(near_surface.z == doctest::Approx(surface.z).epsilon(1e-3));
}

TEST_CASE("atmosphere: the aerial perspective's slices run from the camera to the end of the atmosphere")
{
    using rendering_engine::aerial_perspective_slice_coordinate;
    using rendering_engine::aerial_perspective_slice_distance;
    atmosphere_settings s{};
    const float r = s.planet_radius + 8.0f;
    const auto range = rendering_engine::aerial_perspective_range_of(s, r);
    CHECK(range.reach == s.aerial_perspective_distance);
    // The longest ray grazes the ground on its way out.
    const float top = s.planet_radius + s.atmosphere_height;
    CHECK(range.end == doctest::Approx(std::sqrt(r * r - s.planet_radius * s.planet_radius) +
                                       std::sqrt(top * top - s.planet_radius * s.planet_radius)));

    CHECK(aerial_perspective_slice_distance(0, range) == 0.0f);
    CHECK(aerial_perspective_slice_distance(rendering_engine::aerial_perspective_near_slices - 1, range) ==
          doctest::Approx(range.reach));
    CHECK(aerial_perspective_slice_distance(rendering_engine::aerial_perspective_slices - 1, range) ==
          doctest::Approx(range.end));
    for (uint32_t slice = 1; slice < rendering_engine::aerial_perspective_slices; ++slice)
    {
        const float before = aerial_perspective_slice_distance(slice - 1, range);
        const float after = aerial_perspective_slice_distance(slice, range);
        CHECK(after > before);
        CHECK(aerial_perspective_slice_coordinate(after, range) ==
              doctest::Approx(static_cast<float>(slice)).epsilon(1e-4));
        CHECK(aerial_perspective_slice_coordinate((before + after) * 0.5f, range) ==
              doctest::Approx(static_cast<float>(slice) - 0.5f).epsilon(1e-3));
    }
    CHECK(aerial_perspective_slice_coordinate(-1.0f, range) == 0.0f);
    CHECK(aerial_perspective_slice_coordinate(1.0e6f, range) ==
          static_cast<float>(rendering_engine::aerial_perspective_slices - 1));

    // A reach past the end of the atmosphere keeps the slices in order.
    s.aerial_perspective_distance = 5000.0f;
    const auto far_range = rendering_engine::aerial_perspective_range_of(s, r);
    CHECK(far_range.end > far_range.reach);
}

TEST_CASE("atmosphere: the aerial perspective's slices follow the march between and past them")
{
    const atmosphere_model& model = earth();
    const math::vec3 light{1.0f};
    const float r = model.bottom() + 5.0f;
    const auto range = rendering_engine::aerial_perspective_range_of(atmosphere_settings{}, r);
    const math::vec3 view = sun_at_elevation(-1.0f);
    const math::vec3 sun = sun_at_elevation(30.0f);
    const auto column = model.march_aerial_perspective(r, view, sun, light, range);
    // Near, far and past the near slices, wherever a point falls among them.
    const float distances[] = {0.05f, 1.0f, 3.7f, 10.0f, 33.0f, 60.0f, 70.0f, 130.0f, 250.0f};
    for (const float distance : distances)
    {
        CAPTURE(distance);
        const auto sampled = rendering_engine::sample_aerial_perspective(column, distance, range);
        const auto marched = model.aerial_perspective(r, view, sun, light, distance);
        CHECK(sampled.in_scattering.x == doctest::Approx(marched.in_scattering.x).epsilon(0.01));
        CHECK(sampled.in_scattering.z == doctest::Approx(marched.in_scattering.z).epsilon(0.01));
        CHECK(std::abs(sampled.transmittance.x - marched.transmittance.x) < 0.005f);
        CHECK(std::abs(sampled.transmittance.z - marched.transmittance.z) < 0.005f);
    }

    // Nothing marks the reach: a surface that recedes through it changes as
    // steadily as before it.
    const auto at = [&](float distance)
    { return rendering_engine::sample_aerial_perspective(column, distance, range).in_scattering.z; };
    const float before = at(range.reach) - at(range.reach - 1.0f);
    const float after = at(range.reach + 1.0f) - at(range.reach);
    CHECK(before > 0.0f);
    CHECK(after == doctest::Approx(before).epsilon(0.1));
    CHECK(at(range.reach + 1e-3f) == doctest::Approx(at(range.reach - 1e-3f)).epsilon(1e-4));
}

TEST_CASE("atmosphere: the aerial perspective thins with the camera's altitude and thickens with haze")
{
    const math::vec3 light{1.0f};
    const math::vec3 sun = sun_at_elevation(40.0f);
    // Along the horizontal, the sun off to the side.
    const math::vec3 view{0.0f, 1.0f, 0.0f};
    atmosphere_settings s{};
    s.ground_height = 200.0f;
    const auto seen = [&](const atmosphere_model& model, float world_z, float distance)
    {
        const float r = rendering_engine::atmosphere_view_radius(model.settings(), world_z);
        return model.aerial_perspective(r, view, sun, light, distance);
    };
    const atmosphere_model clear{s};
    const auto low = seen(clear, 210.0f, 60.0f);
    const auto high = seen(clear, 8200.0f, 60.0f);
    CHECK(luminance(high.transmittance) > luminance(low.transmittance) * 1.5f);
    CHECK(luminance(high.in_scattering) < luminance(low.in_scattering));
    // The altitude counts from the ground the settings name.
    CHECK(seen(clear, 8200.0f, 60.0f).transmittance.z ==
          doctest::Approx(seen(earth(), 8000.0f, 60.0f).transmittance.z).epsilon(1e-3));

    atmosphere_settings hazy = s;
    hazy.mie_scattering *= 8.0f;
    hazy.mie_absorption *= 8.0f;
    const atmosphere_model haze{hazy};
    const auto clear_mid = seen(clear, 210.0f, 10.0f);
    const auto haze_mid = seen(haze, 210.0f, 10.0f);
    CHECK(luminance(haze_mid.transmittance) < luminance(clear_mid.transmittance));
    CHECK(luminance(haze_mid.in_scattering) > luminance(clear_mid.in_scattering));
    // Farther is always more air.
    CHECK(luminance(seen(clear, 210.0f, 1.0f).transmittance) > luminance(clear_mid.transmittance));
    CHECK(luminance(clear_mid.transmittance) > luminance(low.transmittance));
}

TEST_CASE("atmosphere: the estimate of the aerial perspective keeps to the march in front of the scene's surfaces")
{
    using rendering_engine::estimate_aerial_perspective;
    const atmosphere_model& model = earth();
    rendering_engine::atmosphere_sun sun{};
    sun.illuminance = math::vec3{4.0f, 5.0f, 6.0f};
    sun.present = true;
    const float heights[] = {0.002f, 0.5f, 2.0f, 8.0f};
    const float sun_elevations[] = {60.0f, 30.0f, 10.0f};
    const float view_elevations[] = {-10.0f, -3.0f, -0.5f, 0.0f, 1.0f, 3.0f, 10.0f};
    const float distances[] = {0.05f, 1.0f, 10.0f, 60.0f, 100.0f};
    int compared = 0;
    for (const float height : heights)
    {
        const float r = model.bottom() + height;
        for (const float sun_elevation : sun_elevations)
        {
            sun.direction = sun_at_elevation(sun_elevation);
            const auto estimate = rendering_engine::make_aerial_perspective_estimate(model, r, sun);
            CHECK(estimate.sun.w == doctest::Approx(height).epsilon(0.1));
            for (const float elevation : view_elevations)
            {
                // Off to the side of the sun.
                const math::vec3 along = sun_at_elevation(elevation);
                const math::vec3 view{0.0f, along.x, along.z};
                for (const float distance : distances)
                {
                    // Where the scene's surfaces are: from the ground up to a high mountain's top.
                    const float end = math::length(math::vec3{0.0f, 0.0f, r} + view * distance) - model.bottom();
                    if (end < -0.1f || end > 9.0f)
                    {
                        continue;
                    }
                    CAPTURE(height);
                    CAPTURE(sun_elevation);
                    CAPTURE(elevation);
                    CAPTURE(distance);
                    const auto air = estimate_aerial_perspective(estimate, height, view, distance);
                    const auto march = model.aerial_perspective(r, view, sun.direction, sun.illuminance, distance);
                    CHECK(std::abs(air.transmittance.x - march.transmittance.x) < 0.01f);
                    CHECK(std::abs(air.transmittance.y - march.transmittance.y) < 0.01f);
                    CHECK(std::abs(air.transmittance.z - march.transmittance.z) < 0.01f);
                    CHECK(luminance(air.in_scattering) == doctest::Approx(luminance(march.in_scattering)).epsilon(0.1));
                    ++compared;
                }
            }
        }
    }
    CHECK(compared > 100);

    // Nothing in front of a surface at the camera, no light without a sun, and finite values from above the air down
    // to below the ground and out past the reach.
    const math::vec3 surface{0.25f, 0.5f, 0.125f};
    const float r = model.bottom() + 0.5f;
    const auto estimate = rendering_engine::make_aerial_perspective_estimate(model, r, sun);
    CHECK(estimate_aerial_perspective(estimate, 0.5f, sun_at_elevation(-3.0f), 0.0f).apply(surface) == surface);
    const auto dark = rendering_engine::make_aerial_perspective_estimate(model, r, {});
    CHECK(estimate_aerial_perspective(dark, 0.5f, sun_at_elevation(0.0f), 50.0f).in_scattering == math::vec3{0.0f});
    const float extremes[] = {-1.0f, 0.0f, 100.0f};
    for (const float height : extremes)
    {
        const auto air = estimate_aerial_perspective(estimate, height, sun_at_elevation(-80.0f), 1.0e6f);
        CHECK(std::isfinite(luminance(air.in_scattering)));
        CHECK(luminance(air.transmittance) >= 0.0f);
        CHECK(luminance(air.transmittance) < 1.0f);
    }
}

TEST_CASE("atmosphere: the aerial perspective's rays are the camera's through each point of the view")
{
    using rendering_engine::make_aerial_perspective_rays;
    const math::vec3 eye{10.0f, -4.0f, 30.0f};
    const math::vec3 forward = math::normalize(math::vec3{1.0f, 2.0f, -0.5f});
    const math::vec3 world_up{0.0f, 0.0f, 1.0f};
    const math::mat4 view = math::look_at(eye, eye + forward, world_up);
    const math::mat4 projection = math::perspective_reversed(1.0f, 16.0f / 9.0f, 0.1f, 50000.0f);
    const auto rays = make_aerial_perspective_rays(view, projection);
    const auto direction = [](const rendering_engine::aerial_perspective_rays& set, float x, float y)
    {
        const math::vec4 sum = set.center + set.right * x + set.up * y;
        return math::normalize(math::vec3{sum.x, sum.y, sum.z});
    };
    CHECK(math::dot(direction(rays, 0.0f, 0.0f), forward) == doctest::Approx(1.0f));
    CHECK(rays.center.w == 0.0f);
    CHECK(rays.right.w == 0.0f);
    CHECK(rays.up.w == 0.0f);
    const math::vec3 points[] = {
        eye + forward * 100.0f, eye + forward * 100.0f + math::vec3{20.0f, -10.0f, 5.0f}, eye + forward * 7.0f};
    for (const math::vec3& point : points)
    {
        const math::vec4 clip = projection * view * math::vec4{point, 1.0f};
        CHECK(math::dot(direction(rays, clip.x / clip.w, clip.y / clip.w), math::normalize(point - eye)) ==
              doctest::Approx(1.0f).epsilon(1e-5));
    }

    // Far from the origin the rays are the same: they never hold the
    // camera's position.
    const math::vec3 away{4.0e6f, -3.0e6f, 8000.0f};
    math::mat4 far_view = view;
    const math::vec4 moved = view * math::vec4{-away, 0.0f};
    far_view.data()[12] += moved.x;
    far_view.data()[13] += moved.y;
    far_view.data()[14] += moved.z;
    const auto far_rays = make_aerial_perspective_rays(far_view, projection);
    CHECK(far_rays.center == rays.center);
    CHECK(far_rays.right == rays.right);
    CHECK(far_rays.up == rays.up);

    // An infinite far plane keeps them, and an orthographic view looks
    // forward everywhere, from as high as the view plane is there.
    const auto infinite =
        make_aerial_perspective_rays(view, math::perspective_reversed_infinite(1.0f, 16.0f / 9.0f, 0.1f));
    CHECK(math::dot(direction(infinite, 0.7f, -0.4f), direction(rays, 0.7f, -0.4f)) == doctest::Approx(1.0f));

    const math::vec3 level{0.0f, 1.0f, 0.0f};
    const auto flat =
        make_aerial_perspective_rays(math::look_at(eye, eye + level, world_up),
                                     math::ortho_reversed(-3000.0f, 3000.0f, -2000.0f, 2000.0f, 0.1f, 50000.0f));
    CHECK(math::dot(direction(flat, 0.9f, -0.9f), level) == doctest::Approx(1.0f));
    CHECK(flat.right.w == doctest::Approx(0.0f));
    CHECK(flat.up.w == doctest::Approx(2.0f).epsilon(1e-3));
}

TEST_CASE("atmosphere: tables and faces built over the job pool match the ones built inline")
{
    atmosphere_settings s{};
    s.mie_anisotropy = 0.7f;
    core::job_pool jobs;
    const atmosphere_model inline_model{s};
    const atmosphere_model pooled{s, &jobs};
    const auto a = inline_model.multiple_scattering_texels();
    const auto b = pooled.multiple_scattering_texels();
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        CHECK(a[i] == b[i]);
    }
    const auto ta = inline_model.transmittance_texels();
    const auto tb = pooled.transmittance_texels();
    REQUIRE(ta.size() == tb.size());
    bool same = true;
    for (std::size_t i = 0; i < ta.size(); ++i)
    {
        same = same && ta[i] == tb[i];
    }
    CHECK(same);

    const float r = inline_model.bottom() + 0.01f;
    const auto fa = inline_model.environment_faces(r, sun_at_elevation(20.0f), math::vec3{1.0f}, 3);
    const auto fb = pooled.environment_faces(r, sun_at_elevation(20.0f), math::vec3{1.0f}, 3, &jobs);
    CHECK(fa == fb);
}

TEST_CASE("atmosphere: the GPU block carries the settings, the view radius and the sun")
{
    atmosphere_settings s{};
    rendering_engine::atmosphere_sun sun{};
    sun.direction = math::vec3{0.0f, 0.6f, 0.8f};
    sun.illuminance = math::vec3{2.0f, 3.0f, 4.0f};
    sun.present = true;
    const auto block = rendering_engine::pack_atmosphere_block(s, s.planet_radius + 0.25f, sun);
    CHECK(block[0] == s.rayleigh_scattering.x);
    CHECK(block[3] == s.rayleigh_scale_height);
    CHECK(block[7] == s.mie_anisotropy);
    CHECK(block[16] == s.planet_radius);
    CHECK(block[17] == s.planet_radius + s.atmosphere_height);
    CHECK(block[18] == doctest::Approx(s.planet_radius + 0.25f));
    CHECK(block[21] == 0.6f);
    CHECK(block[23] == s.sun_disk_intensity);
    CHECK(block[26] == 4.0f);
    CHECK(block[27] == 1.0f);
}

TEST_CASE("atmosphere: the aerial perspective's block carries the atmosphere's, the rays and the range")
{
    rendering_engine::atmosphere_view view{};
    view.model = &earth();
    view.view_radius = earth().bottom() + 8.0f;
    view.sun.direction = sun_at_elevation(30.0f);
    view.sun.illuminance = math::vec3{3.0f};
    view.sun.present = true;
    const rendering_engine::aerial_perspective_rays rays{
        math::vec4{1.0f, 2.0f, 3.0f, 4.0f}, math::vec4{5.0f, 6.0f, 7.0f, 8.0f}, math::vec4{9.0f, 10.0f, 11.0f, 12.0f}};
    const auto range = rendering_engine::aerial_perspective_range_of(view.model->settings(), view.view_radius);
    const auto block = rendering_engine::pack_aerial_perspective_block(view, rays, range);
    const auto atmosphere = rendering_engine::pack_atmosphere_block(view.model->settings(), view.view_radius, view.sun);
    for (std::size_t i = 0; i < atmosphere.size(); ++i)
    {
        CHECK(block[i] == atmosphere[i]);
    }
    for (std::size_t i = 0; i < 12; ++i)
    {
        CHECK(block[atmosphere.size() + i] == static_cast<float>(i + 1));
    }
    CHECK(block[40] == view.model->settings().aerial_perspective_distance);
    CHECK(block[41] == range.end);
}

TEST_CASE("atmosphere: the sun is the first directional light among the enabled lights")
{
    rendering_engine::light_proxy ambient{};
    ambient.type = rendering_engine::light_type::ambient;
    rendering_engine::light_proxy first{};
    first.type = rendering_engine::light_type::directional;
    first.direction = math::vec3{0.0f, 0.0f, -2.0f};
    first.intensity = 5.0f;
    rendering_engine::light_proxy second = first;
    second.direction = math::vec3{1.0f, 0.0f, 0.0f};

    const rendering_engine::light_proxy* lights[] = {&ambient, &first, &second};
    const rendering_engine::atmosphere_sun sun = rendering_engine::atmosphere_sun_of(lights);
    CHECK(sun.present);
    CHECK(sun.direction.z == doctest::Approx(1.0f));
    CHECK(sun.illuminance.x == doctest::Approx(5.0f));

    const rendering_engine::light_proxy* none[] = {&ambient};
    CHECK_FALSE(rendering_engine::atmosphere_sun_of(none).present);
}
