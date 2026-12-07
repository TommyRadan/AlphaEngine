// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>

#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/light_selection.hpp>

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
