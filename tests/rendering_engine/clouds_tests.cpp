// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/clouds.hpp>
#include <rendering_engine/lighting/light_selection.hpp>

namespace math = core::math;
using rendering_engine::cloud_settings;

namespace
{
    // The mean absolute difference between texel channel @p c of rows
    // @p a and @p b of slice 0 of @p volume (rows along y).
    double row_difference(const rendering_engine::cloud_noise_volume& volume, uint32_t a, uint32_t b, int c)
    {
        const uint32_t n = volume.size;
        double sum = 0.0;
        for (uint32_t x = 0; x < n; ++x)
        {
            const int va = volume.texels[(static_cast<std::size_t>(a) * n + x) * 4 + c];
            const int vb = volume.texels[(static_cast<std::size_t>(b) * n + x) * 4 + c];
            sum += std::abs(va - vb);
        }
        return sum / n;
    }

    math::vec3 sun_at_elevation(float degrees)
    {
        const float radians = degrees * math::pi / 180.0f;
        return {std::cos(radians), 0.0f, std::sin(radians)};
    }
} // namespace

TEST_CASE("clouds: the Worley and Perlin noises repeat across the unit cube")
{
    const math::vec3 points[] = {{0.1f, 0.2f, 0.3f}, {0.95f, 0.01f, 0.5f}, {0.0f, 0.5f, 0.999f}};
    for (const math::vec3& p : points)
    {
        const float worley = rendering_engine::tileable_worley(p, 8, 7);
        CHECK(rendering_engine::tileable_worley(p + math::vec3{1.0f, 0.0f, 0.0f}, 8, 7) == doctest::Approx(worley));
        CHECK(rendering_engine::tileable_worley(p + math::vec3{0.0f, -1.0f, 1.0f}, 8, 7) == doctest::Approx(worley));
        CHECK(worley >= 0.0f);
        CHECK(worley <= 1.0f);
        const float perlin = rendering_engine::tileable_perlin(p, 4, 3);
        CHECK(rendering_engine::tileable_perlin(p + math::vec3{0.0f, 1.0f, 0.0f}, 4, 3) == doctest::Approx(perlin));
        CHECK(perlin >= 0.0f);
        CHECK(perlin <= 1.0f);
    }
    // The noise varies: not every point gives the same value.
    CHECK(rendering_engine::tileable_worley({0.1f, 0.1f, 0.1f}, 8, 7) !=
          rendering_engine::tileable_worley({0.43f, 0.77f, 0.2f}, 8, 7));
}

TEST_CASE("clouds: the shape noise tiles, its last row running into its first")
{
    const rendering_engine::cloud_noise_volume shape = rendering_engine::generate_cloud_shape_noise(16);
    REQUIRE(shape.size == 16);
    REQUIRE(shape.texels.size() == static_cast<std::size_t>(16) * 16 * 16 * 4);
    for (int c = 0; c < 4; ++c)
    {
        // Across the wrap the noise changes no more than between two rows
        // inside it, with room for the rows' own spread.
        double inside = 0.0;
        for (uint32_t y = 0; y + 1 < shape.size; ++y)
        {
            inside += row_difference(shape, y, y + 1, c);
        }
        inside /= static_cast<double>(shape.size - 1);
        CHECK(row_difference(shape, shape.size - 1, 0, c) < inside * 2.5 + 1.0);
    }
}

TEST_CASE("clouds: the noises built over the job pool match the ones built inline")
{
    core::job_pool jobs;
    CHECK(rendering_engine::generate_cloud_shape_noise(8).texels ==
          rendering_engine::generate_cloud_shape_noise(8, &jobs).texels);
    CHECK(rendering_engine::generate_cloud_detail_noise(8).texels ==
          rendering_engine::generate_cloud_detail_noise(8, &jobs).texels);
    const std::vector<uint8_t> weather = rendering_engine::generate_cloud_weather(32);
    CHECK(weather == rendering_engine::generate_cloud_weather(32, &jobs));
    REQUIRE(weather.size() == static_cast<std::size_t>(32) * 32 * 4);
    // The weather's coverage spans clear sky and cloud.
    int low = 255;
    int high = 0;
    for (std::size_t i = 0; i < weather.size(); i += 4)
    {
        low = std::min<int>(low, weather[i]);
        high = std::max<int>(high, weather[i]);
    }
    CHECK(low < 64);
    CHECK(high > 192);
}

TEST_CASE("clouds: through an atmosphere the clouds take the sun's colour at their height and the sky's light")
{
    const rendering_engine::atmosphere_model model{rendering_engine::atmosphere_settings{}};
    rendering_engine::atmosphere_view view{};
    view.model = &model;
    view.sun.present = true;
    view.sun.illuminance = math::vec3{3.0f, 3.0f, 3.0f};
    const rendering_engine::view_lights lights{};
    const cloud_settings clouds{};

    view.sun.direction = sun_at_elevation(60.0f);
    const rendering_engine::cloud_lighting noon = rendering_engine::compute_cloud_lighting(clouds, view, lights);
    view.sun.direction = sun_at_elevation(2.0f);
    const rendering_engine::cloud_lighting dusk = rendering_engine::compute_cloud_lighting(clouds, view, lights);

    CHECK(math::length(noon.sun_direction - sun_at_elevation(60.0f)) == doctest::Approx(0.0f).epsilon(1e-5));
    // At noon the light is nearly white and bright; at dusk dimmer and redder.
    CHECK(noon.sun_light.z > dusk.sun_light.z);
    CHECK(dusk.sun_light.x / dusk.sun_light.z > noon.sun_light.x / noon.sun_light.z);
    // The sky around the clouds is blue at noon.
    CHECK(noon.ambient.z > noon.ambient.x);
    // The layer sits above most of the air, so its sun is brighter than the ground's.
    const float ground = model.bottom() + 0.001f;
    CHECK(dusk.sun_light.x > model.sun_transmittance(ground, sun_at_elevation(2.0f).z).x * 3.0f);

    view.sun.present = false;
    const rendering_engine::cloud_lighting night = rendering_engine::compute_cloud_lighting(clouds, view, lights);
    CHECK(night.sun_light.x == 0.0f);
    CHECK(night.ambient.x == 0.0f);
}

TEST_CASE("clouds: without an atmosphere the clouds take the view's first directional light and its ambient")
{
    rendering_engine::light_proxy sun{};
    sun.type = rendering_engine::light_type::directional;
    sun.direction = math::vec3{0.0f, 0.0f, -1.0f};
    sun.color = math::vec3{1.0f, 0.5f, 0.25f};
    sun.intensity = 2.0f;
    rendering_engine::view_lights lights{};
    lights.directional = {&sun};
    lights.ambient = math::vec3{0.1f, 0.2f, 0.3f};

    const rendering_engine::cloud_lighting lighting =
        rendering_engine::compute_cloud_lighting(cloud_settings{}, rendering_engine::atmosphere_view{}, lights);
    CHECK(lighting.sun_direction.z == doctest::Approx(1.0f));
    CHECK(lighting.sun_light.x == doctest::Approx(2.0f));
    CHECK(lighting.sun_light.z == doctest::Approx(0.5f));
    CHECK(lighting.ambient.y == doctest::Approx(0.2f));
}

TEST_CASE("clouds: the GPU block carries the layer, the wind's offset and the held settings")
{
    cloud_settings clouds{};
    clouds.bottom = 1000.0f;
    clouds.thickness = 2000.0f;
    clouds.coverage = 1.5f;
    clouds.steps = 500;
    clouds.wind = math::vec2{10.0f, -2.0f};
    rendering_engine::cloud_lighting lighting{};
    lighting.sun_light = math::vec3{1.0f, 2.0f, 3.0f};
    const math::mat4 identity{};
    const auto block = rendering_engine::pack_cloud_block(
        clouds, lighting, 6.0e6f, 5.0f, math::vec3{1.0f, 2.0f, 105.0f}, 3.0f, 7.0f, identity);
    CHECK(block[0] == 6.0e6f);
    CHECK(block[1] == 6.0e6f + 1000.0f);
    CHECK(block[2] == 6.0e6f + 3000.0f);
    CHECK(block[3] == 6.0e6f + 100.0f);
    CHECK(block[4] == 1.0f);
    CHECK(block[12] == doctest::Approx(30.0f));
    CHECK(block[13] == doctest::Approx(-6.0f));
    CHECK(block[15] == 128.0f);
    CHECK(block[23] == 7.0f);
    CHECK(block[26] == 3.0f);
    CHECK(block[34] == 105.0f);
    CHECK(block[35] == 5.0f);
    CHECK(block[36] == identity.data()[0]);

    cloud_settings other = clouds;
    CHECK(other == clouds);
    other.light_steps = 3;
    CHECK_FALSE(other == clouds);
}
