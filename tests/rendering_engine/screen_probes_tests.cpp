// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <string>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/lighting/screen_probes.hpp>
#include <rendering_engine/passes/screen_probe_pass.hpp>

namespace
{
    namespace re = rendering_engine;
    namespace math = core::math;

    constexpr float pi = 3.14159265358979f;

    // The harmonics of the light @p radiance gives along each direction,
    // integrated over the sphere as the trace does, over @p count rays.
    template<typename Radiance>
    re::screen_probe_sh project(Radiance radiance, uint32_t count)
    {
        re::screen_probe_sh sh{};
        for (uint32_t i = 0; i < count; ++i)
        {
            const math::vec3 d = re::screen_probe_direction(i, count);
            const re::screen_probe_sh basis = re::screen_probe_basis(d);
            const float l = radiance(d);
            for (std::size_t k = 0; k < sh.size(); ++k)
            {
                sh[k] += basis[k] * l * 4.0f * pi / static_cast<float>(count);
            }
        }
        return sh;
    }

    math::vec3 transform_direction(const math::mat4& m, const math::vec3& d)
    {
        return {m.m[0] * d.x + m.m[4] * d.y + m.m[8] * d.z,
                m.m[1] * d.x + m.m[5] * d.y + m.m[9] * d.z,
                m.m[2] * d.x + m.m[6] * d.y + m.m[10] * d.z};
    }
} // namespace

TEST_CASE("screen probes: the grid covers the view with a probe a tile, each on its tile's centre")
{
    const re::screen_probe_grid grid = re::screen_probe_grid::of(1920, 1080);
    CHECK(grid.columns == 120);
    CHECK(grid.rows == 68);
    CHECK(grid.count() == 120u * 68u);
    CHECK(re::screen_probe_grid::of(17, 1).columns == 2);
    CHECK(re::screen_probe_grid::of(0, 0).count() == 0);

    const auto first = re::screen_probe_pixel(0, 0, 1920, 1080);
    CHECK(first[0] == 8);
    CHECK(first[1] == 8);
    // The last row's centre lies below the view, which holds it inside.
    const auto last = re::screen_probe_pixel(119, 67, 1920, 1080);
    CHECK(last[0] == 1912);
    CHECK(last[1] == 1079);
}

TEST_CASE("screen probes: the rays' directions are unit vectors spread over the whole sphere")
{
    math::vec3 sum{0.0f, 0.0f, 0.0f};
    for (uint32_t i = 0; i < re::screen_probe_rays; ++i)
    {
        const math::vec3 d = re::screen_probe_direction(i, re::screen_probe_rays);
        CHECK(math::length(d) == doctest::Approx(1.0f).epsilon(1e-4));
        sum = sum + d;
    }
    // Evenly spread, they cancel out.
    CHECK(math::length(sum) / static_cast<float>(re::screen_probe_rays) < 0.05f);
}

TEST_CASE("screen probes: uniform light of radiance L gives pi L of irradiance about any normal")
{
    const re::screen_probe_sh sh = project([](const math::vec3&) { return 2.0f; }, re::screen_probe_rays);
    for (const math::vec3 n :
         {math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::normalize(math::vec3{-0.3f, 0.4f, -0.8f})})
    {
        CHECK(re::screen_probe_irradiance(sh, n) == doctest::Approx(2.0f * pi).epsilon(0.02));
    }
}

TEST_CASE("screen probes: light from above lights an upward normal and leaves a downward one dark")
{
    // Radiance 1 over the upper hemisphere: pi of irradiance facing up.
    const re::screen_probe_sh sh = project([](const math::vec3& d) { return d.y > 0.0f ? 1.0f : 0.0f; }, 1024);
    const float up = re::screen_probe_irradiance(sh, math::vec3{0.0f, 1.0f, 0.0f});
    const float side = re::screen_probe_irradiance(sh, math::vec3{1.0f, 0.0f, 0.0f});
    const float down = re::screen_probe_irradiance(sh, math::vec3{0.0f, -1.0f, 0.0f});
    // Order one rings: within a tenth of pi facing the light, a little
    // light leaking under it, never below 0.
    CHECK(up == doctest::Approx(pi).epsilon(0.1));
    CHECK(side == doctest::Approx(0.5f * pi).epsilon(0.05));
    CHECK(down < 0.15f * pi);
    CHECK(down >= 0.0f);
}

TEST_CASE("screen probes: a probe keeps most of its history, and a first frame takes its rays alone")
{
    const re::screen_probe_sh history{1.0f, 0.0f, 0.0f, 0.0f};
    const re::screen_probe_sh current{0.0f, 1.0f, 0.0f, 0.0f};
    const re::screen_probe_sh blended = re::screen_probe_blend(history, current, true);
    CHECK(blended[0] == doctest::Approx(re::screen_probe_history_weight));
    CHECK(blended[1] == doctest::Approx(1.0f - re::screen_probe_history_weight));
    CHECK(re::screen_probe_blend(history, current, false) == current);
}

TEST_CASE("screen probes: a probe counts for a pixel at its depth and not across a depth edge")
{
    CHECK(re::screen_probe_depth_weight(10.0f, 10.0f) == doctest::Approx(1.0f));
    CHECK(re::screen_probe_depth_weight(10.0f, 10.5f) == doctest::Approx(0.5f));
    CHECK(re::screen_probe_depth_weight(10.0f, 11.0f) == 0.0f);
    CHECK(re::screen_probe_depth_weight(10.0f, 30.0f) == 0.0f);
}

TEST_CASE("screen probes: each frame's rotation is a rotation, and changes from frame to frame")
{
    for (uint64_t frame = 0; frame < 8; ++frame)
    {
        const math::mat4 r = re::screen_probe_rotation(frame);
        const math::vec3 x = transform_direction(r, {1.0f, 0.0f, 0.0f});
        const math::vec3 y = transform_direction(r, {0.0f, 1.0f, 0.0f});
        const math::vec3 z = transform_direction(r, {0.0f, 0.0f, 1.0f});
        CHECK(math::length(x) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(math::length(y) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(math::dot(x, y) == doctest::Approx(0.0f).epsilon(1e-4));
        // Right-handed: x cross y is z.
        CHECK(math::dot(math::cross(x, y), z) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(r.m[15] == 1.0f);
    }
    const math::mat4 a = re::screen_probe_rotation(1);
    const math::mat4 b = re::screen_probe_rotation(2);
    CHECK(std::fabs(a.m[0] - b.m[0]) + std::fabs(a.m[5] - b.m[5]) + std::fabs(a.m[10] - b.m[10]) > 1e-3f);
}

TEST_CASE("screen probes: without compute the pass builds nothing and never runs")
{
    rendering_engine::gpu::backend::null::null_device device;
    REQUIRE_FALSE(device.features().compute);
    re::screen_probe_pass pass{device};
    CHECK(std::string{pass.name()} == re::builtin_passes::screen_probes);
    CHECK(device.pipeline_errors().empty());
}

TEST_CASE("screen probes: without ray queries the trace through the distance field and the gather are made against "
          "their layouts")
{
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    REQUIRE_FALSE(device.features().ray_query);
    re::screen_probe_pass pass{device};
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    CHECK(std::string{pass.name()} == re::builtin_passes::screen_probes);
}
