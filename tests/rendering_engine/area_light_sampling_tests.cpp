// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <core/math/constants.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/lighting/area_light_sampling.hpp>
#include <rendering_engine/lighting/ltc.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::area_light_point;
    using rendering_engine::area_light_shape;
    using rendering_engine::area_light_surface;

    constexpr uint32_t side = 64;

    // The irradiance per unit of radiance @p surface gives the point
    // @p position of normal @p normal, estimated from side x side
    // stratified samples (and the strata of w), unoccluded: the area times
    // the mean of both cosines over the squared distance, where the light
    // emits toward the point.
    double estimate(const area_light_surface& surface, const math::vec3& position, const math::vec3& normal)
    {
        double sum = 0.0;
        uint32_t count = 0;
        for (uint32_t k = 0; k < 4; ++k)
        {
            for (uint32_t j = 0; j < side; ++j)
            {
                for (uint32_t i = 0; i < side; ++i)
                {
                    const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(side);
                    const float v = (static_cast<float>(j) + 0.5f) / static_cast<float>(side);
                    const float w = (static_cast<float>(k) + 0.5f) / 4.0f;
                    const area_light_point point = rendering_engine::sample_area_light(surface, u, v, w);
                    ++count;
                    const math::vec3 to_light = point.position - position;
                    const float distance2 = math::dot(to_light, to_light);
                    const math::vec3 l = to_light / std::sqrt(distance2);
                    const float receiver = math::dot(normal, l);
                    float emitter = -math::dot(point.normal, l);
                    if (surface.two_sided)
                    {
                        emitter = std::abs(emitter);
                    }
                    if (receiver > 0.0f && emitter > 0.0f)
                    {
                        sum += receiver * emitter / distance2;
                    }
                }
            }
        }
        return sum / count * rendering_engine::area_light_surface_area(surface);
    }
} // namespace

TEST_CASE("area light sampling: a rect's samples cover its face, emitting along its normal")
{
    area_light_surface rect;
    rect.center = math::vec3{1.0f, 2.0f, 3.0f};
    rect.axis_x = math::vec3{0.5f, 0.0f, 0.0f};
    rect.axis_y = math::vec3{0.0f, -0.25f, 0.0f};
    CHECK(rendering_engine::area_light_surface_area(rect) == doctest::Approx(0.5f));
    math::vec3 mean{0.0f, 0.0f, 0.0f};
    for (uint32_t j = 0; j < side; ++j)
    {
        for (uint32_t i = 0; i < side; ++i)
        {
            const area_light_point point =
                rendering_engine::sample_area_light(rect, (i + 0.5f) / side, (j + 0.5f) / side, 0.5f);
            const math::vec3 offset = point.position - rect.center;
            CHECK(std::abs(offset.x) <= 0.5f);
            CHECK(std::abs(offset.y) <= 0.25f);
            CHECK(offset.z == doctest::Approx(0.0f));
            CHECK(point.normal.z == doctest::Approx(-1.0f));
            mean += point.position;
        }
    }
    mean = mean / static_cast<float>(side * side);
    CHECK(mean.x == doctest::Approx(1.0f));
    CHECK(mean.y == doctest::Approx(2.0f));
}

TEST_CASE("area light sampling: a disc's samples lie inside it, uniformly by area")
{
    area_light_surface disc;
    disc.shape = area_light_shape::disc;
    disc.axis_x = math::vec3{0.4f, 0.0f, 0.0f};
    disc.axis_y = math::vec3{0.0f, 0.4f, 0.0f};
    CHECK(rendering_engine::area_light_surface_area(disc) == doctest::Approx(math::pi * 0.16f));
    double mean_r2 = 0.0;
    for (uint32_t j = 0; j < side; ++j)
    {
        for (uint32_t i = 0; i < side; ++i)
        {
            const area_light_point point =
                rendering_engine::sample_area_light(disc, (i + 0.5f) / side, (j + 0.5f) / side, 0.5f);
            const float r2 = math::dot(point.position, point.position);
            CHECK(r2 <= 0.16f + 1e-5f);
            mean_r2 += r2;
        }
    }
    // Uniform over a disc of radius R, r^2 averages R^2 / 2.
    CHECK(mean_r2 / (side * side) == doctest::Approx(0.08).epsilon(0.01));
}

TEST_CASE("area light sampling: a tube's samples lie on its capsule, the cylinder and caps by area")
{
    area_light_surface tube;
    tube.shape = area_light_shape::tube;
    tube.center = math::vec3{0.0f, 0.0f, 1.0f};
    tube.axis_x = math::vec3{0.0f, 0.6f, 0.0f};
    tube.radius = 0.1f;
    const float cylinder = 2.0f * math::pi * 0.1f * 1.2f;
    const float caps = 4.0f * math::pi * 0.01f;
    CHECK(rendering_engine::area_light_surface_area(tube) == doctest::Approx(cylinder + caps));
    uint32_t on_cylinder = 0;
    const uint32_t count = 1000;
    for (uint32_t k = 0; k < count; ++k)
    {
        const float w = (k + 0.5f) / count;
        const area_light_point point = rendering_engine::sample_area_light(tube, 0.3f, 0.7f, w);
        // Its distance to the axis segment is the radius, along its normal.
        const math::vec3 offset = point.position - tube.center;
        const float along = std::clamp(offset.y, -0.6f, 0.6f);
        const math::vec3 foot{0.0f, along, 0.0f};
        CHECK(math::length(offset - foot) == doctest::Approx(0.1f).epsilon(1e-4));
        CHECK(math::dot(point.normal, offset - foot) > 0.0f);
        if (std::abs(offset.y) < 0.6f - 1e-4f)
        {
            ++on_cylinder;
        }
    }
    CHECK(static_cast<float>(on_cylinder) / count == doctest::Approx(cylinder / (cylinder + caps)).epsilon(0.01));
}

TEST_CASE("area light sampling: the samples' estimate is each shape's light, as integrated directly")
{
    const math::vec3 up{0.0f, 0.0f, 1.0f};
    const math::vec3 view = math::normalize(math::vec3{-1.0f, 0.2f, 1.0f});

    // A rect facing down, 1.5 above a floor point beside it.
    area_light_surface rect;
    rect.center = math::vec3{0.0f, 0.0f, 1.5f};
    rect.axis_x = math::vec3{0.5f, 0.0f, 0.0f};
    rect.axis_y = math::vec3{0.0f, -0.25f, 0.0f};
    const math::vec3 point{0.8f, 0.3f, 0.0f};
    rendering_engine::ltc_rect ltc_rect;
    ltc_rect.center = rect.center;
    ltc_rect.half_x = rect.axis_x;
    ltc_rect.half_y = rect.axis_y;
    const float rect_exact =
        math::pi * rendering_engine::integrate_rect_light(point, up, view, 0.5f, ltc_rect, 256).diffuse;
    CHECK(estimate(rect, point, up) == doctest::Approx(rect_exact).epsilon(0.01));

    // A disc over the point, facing it: pi r^2 / (r^2 + h^2).
    area_light_surface disc;
    disc.shape = area_light_shape::disc;
    disc.center = math::vec3{0.0f, 0.0f, 2.0f};
    disc.axis_x = math::vec3{0.6f, 0.0f, 0.0f};
    disc.axis_y = math::vec3{0.0f, -0.6f, 0.0f};
    CHECK(estimate(disc, math::vec3{0.0f, 0.0f, 0.0f}, up) ==
          doctest::Approx(math::pi * 0.36f / (0.36f + 4.0f)).epsilon(0.01));

    // A tube across the floor point, its capsule integrated element by element.
    area_light_surface tube;
    tube.shape = area_light_shape::tube;
    tube.center = math::vec3{0.0f, 0.0f, 1.5f};
    tube.axis_x = math::vec3{0.2f, 0.6f, 0.0f};
    tube.radius = 0.05f;
    rendering_engine::ltc_tube ltc_tube;
    ltc_tube.center = tube.center;
    ltc_tube.half_axis = tube.axis_x;
    ltc_tube.radius = tube.radius;
    const float tube_exact =
        math::pi * rendering_engine::integrate_tube_light(point, up, view, 0.5f, ltc_tube, 128).diffuse;
    CHECK(estimate(tube, point, up) == doctest::Approx(tube_exact).epsilon(0.02));
}
