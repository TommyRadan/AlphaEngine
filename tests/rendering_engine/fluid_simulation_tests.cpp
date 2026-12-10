// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

#include <core/math/vec3.hpp>
#include <rendering_engine/volumes/fluid_simulation.hpp>

namespace
{
    using rendering_engine::fluid_grid;
    using rendering_engine::fluid_settings;
    using rendering_engine::fluid_shape;

    // A small grid with no forces, losses or sources: what moves it is up to the test.
    fluid_settings still_settings(std::uint32_t size)
    {
        fluid_settings settings{};
        settings.resolution = {size, size, size};
        settings.cell_size = 0.25f;
        settings.buoyancy = 0.0f;
        settings.weight = 0.0f;
        settings.cooling = 0.0f;
        settings.density_dissipation = 0.0f;
        settings.velocity_dissipation = 0.0f;
        settings.vorticity = 0.0f;
        return settings;
    }

    // Deterministic noise in [-1, 1].
    float noise(std::uint32_t& state)
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8u) / static_cast<float>(1u << 23u) - 1.0f;
    }

    void randomise_velocity(fluid_grid& grid, std::uint32_t seed)
    {
        for (std::size_t i = 0; i < grid.u.size(); ++i)
        {
            grid.u[i] = noise(seed);
            grid.v[i] = noise(seed);
            grid.w[i] = noise(seed);
        }
    }

    float rms(const std::vector<float>& values)
    {
        double sum = 0.0;
        for (const float value : values)
        {
            sum += static_cast<double>(value) * value;
        }
        return static_cast<float>(std::sqrt(sum / static_cast<double>(values.size())));
    }

    float total(const std::vector<float>& values)
    {
        return std::accumulate(values.begin(), values.end(), 0.0f);
    }
} // namespace

TEST_CASE("fluid simulation: the pressure solve removes the velocity's divergence")
{
    fluid_settings settings = still_settings(8);
    settings.obstacles[0] = {fluid_shape::box, core::math::vec3{0.0f, 0.0f, 1.0f}, core::math::vec3{0.5f}};
    fluid_grid grid{rendering_engine::fluid_resolution(settings)};
    randomise_velocity(grid, 7u);
    // The walls and the obstacle hold their faces still from the start.
    rendering_engine::advect_fluid_velocity(grid, settings, 0.0f);

    const float before = rms(rendering_engine::fluid_divergence(grid, settings));
    REQUIRE(before > 1.0f);
    rendering_engine::project_fluid(grid, settings, 1000);
    const float after = rms(rendering_engine::fluid_divergence(grid, settings));
    CAPTURE(before);
    CAPTURE(after);
    CHECK(after < before * 1e-4f);

    // The faces of the obstacle's cells carry nothing.
    for (std::uint32_t z = 0; z < 8; ++z)
    {
        for (std::uint32_t y = 0; y < 8; ++y)
        {
            for (std::uint32_t x = 0; x < 8; ++x)
            {
                if (rendering_engine::fluid_cell_solid(settings, x, y, z))
                {
                    CHECK(grid.u[grid.index(x, y, z)] == 0.0f);
                    CHECK(grid.w[grid.index(x, y, z)] == 0.0f);
                }
            }
        }
    }
}

TEST_CASE("fluid simulation: without sources or losses the density is conserved")
{
    fluid_settings settings = still_settings(16);
    fluid_grid grid{rendering_engine::fluid_resolution(settings)};
    // A swirl with no divergence, slow enough to move under a cell a step.
    randomise_velocity(grid, 11u);
    for (float& value : grid.u)
    {
        value *= 0.5f;
    }
    for (float& value : grid.v)
    {
        value *= 0.5f;
    }
    for (float& value : grid.w)
    {
        value *= 0.5f;
    }
    rendering_engine::project_fluid(grid, settings, 400);
    // A ball of smoke in the middle, clear of the walls.
    for (std::uint32_t z = 0; z < 16; ++z)
    {
        for (std::uint32_t y = 0; y < 16; ++y)
        {
            for (std::uint32_t x = 0; x < 16; ++x)
            {
                const float dx = static_cast<float>(x) - 7.5f;
                const float dy = static_cast<float>(y) - 7.5f;
                const float dz = static_cast<float>(z) - 7.5f;
                grid.density[grid.index(x, y, z)] =
                    std::max(0.0f, 1.0f - std::sqrt(dx * dx + dy * dy + dz * dz) / 4.0f);
            }
        }
    }
    const float before = total(grid.density);
    for (int step = 0; step < 20; ++step)
    {
        rendering_engine::step_fluid(grid, settings, 1.0f / 60.0f);
    }
    const float after = total(grid.density);
    CAPTURE(before);
    CAPTURE(after);
    CHECK(after == doctest::Approx(before).epsilon(0.05));
    // It moved.
    CHECK(rms(grid.u) > 0.01f);
}

TEST_CASE("fluid simulation: a source adds density and heat at its rates where it covers the grid")
{
    fluid_settings settings = still_settings(8);
    settings.sources[0] = {fluid_shape::box,
                           core::math::vec3{0.0f, 0.0f, 1.0f},
                           core::math::vec3{0.5f, 0.5f, 0.5f},
                           2.0f,
                           300.0f,
                           core::math::vec3{0.0f}};
    fluid_grid grid{rendering_engine::fluid_resolution(settings)};
    rendering_engine::apply_fluid_sources(grid, settings, 0.5f);
    // The box covers 2 x 2 x 2 cells of 0.25 m.
    CHECK(total(grid.density) == doctest::Approx(8.0f * 2.0f * 0.5f));
    CHECK(total(grid.heat) == doctest::Approx(8.0f * 300.0f * 0.5f));
}

namespace
{
    // The height of the density's centre of mass after 1.5 s of a hot
    // source under a plate, with or without buoyancy.
    float smoke_height(float buoyancy, bool& obstacle_empty)
    {
        fluid_settings settings{};
        settings.resolution = {12, 12, 24};
        settings.cell_size = 0.25f;
        settings.buoyancy = buoyancy;
        settings.sources[0] = {fluid_shape::sphere,
                               core::math::vec3{0.0f, 0.0f, 0.5f},
                               core::math::vec3{0.4f},
                               4.0f,
                               800.0f,
                               core::math::vec3{0.0f}};
        settings.obstacles[0] = {
            fluid_shape::box, core::math::vec3{0.0f, 0.0f, 3.0f}, core::math::vec3{1.0f, 1.0f, 0.25f}};
        fluid_grid grid{rendering_engine::fluid_resolution(settings)};
        for (int step = 0; step < 90; ++step)
        {
            rendering_engine::step_fluid(grid, settings, settings.time_step);
        }
        double mass = 0.0;
        double height = 0.0;
        obstacle_empty = true;
        for (std::uint32_t z = 0; z < 24; ++z)
        {
            for (std::uint32_t y = 0; y < 12; ++y)
            {
                for (std::uint32_t x = 0; x < 12; ++x)
                {
                    const float density = grid.density[grid.index(x, y, z)];
                    mass += density;
                    height += density * (static_cast<double>(z) + 0.5) * 0.25;
                    if (rendering_engine::fluid_cell_solid(settings, x, y, z) && density != 0.0f)
                    {
                        obstacle_empty = false;
                    }
                }
            }
        }
        return mass > 0.0 ? static_cast<float>(height / mass) : 0.0f;
    }
} // namespace

TEST_CASE("fluid simulation: hot smoke rises, and no smoke enters an obstacle")
{
    bool hot_empty = false;
    bool cold_empty = false;
    const float hot = smoke_height(0.02f, hot_empty);
    const float cold = smoke_height(0.0f, cold_empty);
    CAPTURE(hot);
    CAPTURE(cold);
    // The source is centred 0.5 m up; its weight alone keeps it there.
    CHECK(cold < 0.6f);
    CHECK(hot > cold + 0.2f);
    CHECK(hot_empty);
    CHECK(cold_empty);
}

TEST_CASE("fluid simulation: the kernels' parameters carry the settings, the box standing on the node")
{
    fluid_settings settings{};
    settings.resolution = {8, 16, 200};
    settings.cell_size = 0.5f;
    settings.pressure_iterations = 7;
    settings.sources[1] = {fluid_shape::sphere,
                           core::math::vec3{1.0f, 2.0f, 3.0f},
                           core::math::vec3{0.5f},
                           1.5f,
                           900.0f,
                           core::math::vec3{0.0f, 0.0f, 2.0f}};
    const rendering_engine::gpu_fluid_params params = rendering_engine::pack_fluid_params(settings, 0.02f);
    CHECK(params.grid[0] == 8.0f);
    CHECK(params.grid[2] == static_cast<float>(rendering_engine::max_fluid_resolution));
    CHECK(params.grid[3] == 0.5f);
    CHECK(params.origin[0] == -2.0f);
    CHECK(params.origin[1] == -4.0f);
    CHECK(params.origin[2] == 0.0f);
    CHECK(params.origin[3] == doctest::Approx(0.02f));
    CHECK(params.sources[1][3] == static_cast<float>(fluid_shape::sphere));
    CHECK(params.sources[1][7] == 1.5f);
    CHECK(params.sources[1][10] == 2.0f);
    CHECK(params.sources[1][11] == 900.0f);
    CHECK(rendering_engine::fluid_pressure_iterations(settings) == 8u);
    CHECK(rendering_engine::fluid_box_max(settings).z == doctest::Approx(64.0f));
}
