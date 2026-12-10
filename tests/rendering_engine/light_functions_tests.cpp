// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <deque>
#include <memory>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/lighting/light_functions.hpp>
#include <rendering_engine/render_proxies.hpp>

using rendering_engine::light_proxy;
using rendering_engine::light_type;
namespace math = core::math;

namespace
{
    void check_direction(const math::vec3& a, const math::vec3& b)
    {
        CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4));
        CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4));
        CHECK(a.z == doctest::Approx(b.z).epsilon(1e-4));
    }
} // namespace

TEST_CASE("light functions: a spot light's layer spans its cone, its axis at the centre")
{
    const float tan_outer = std::tan(0.5f);
    const math::vec2 centre = rendering_engine::light_function_spot_uv(math::vec3{1.0f, 0.0f, 0.0f}, tan_outer);
    CHECK(centre.x == doctest::Approx(0.5f));
    CHECK(centre.y == doctest::Approx(0.5f));
    // The cone's edge along the tangent reaches the layer's edge.
    const math::vec3 edge = math::normalize(math::vec3{1.0f, tan_outer, 0.0f});
    const math::vec2 at_edge = rendering_engine::light_function_spot_uv(edge, tan_outer);
    CHECK(at_edge.x == doctest::Approx(1.0f));
    CHECK(at_edge.y == doctest::Approx(0.5f));
    // And back: the place a texel stands for maps to that texel.
    for (const math::vec2 uv : {math::vec2{0.1f, 0.8f}, math::vec2{0.5f, 0.25f}, math::vec2{0.95f, 0.05f}})
    {
        const math::vec3 d = rendering_engine::light_function_spot_direction(uv, tan_outer);
        CHECK(math::length(d) == doctest::Approx(1.0f));
        const math::vec2 back = rendering_engine::light_function_spot_uv(d, tan_outer);
        CHECK(back.x == doctest::Approx(uv.x));
        CHECK(back.y == doctest::Approx(uv.y));
    }
}

TEST_CASE("light functions: a point light's layer holds every direction in the octahedral layout")
{
    const math::vec2 forward = rendering_engine::light_function_octahedral(math::vec3{1.0f, 0.0f, 0.0f});
    CHECK(forward.x == doctest::Approx(0.5f));
    CHECK(forward.y == doctest::Approx(0.5f));
    const std::vector<math::vec3> directions{
        math::normalize(math::vec3{1.0f, 2.0f, -0.5f}),
        math::normalize(math::vec3{-1.0f, 0.3f, 0.6f}),
        math::normalize(math::vec3{-0.2f, -0.7f, -0.4f}),
        math::vec3{0.0f, 0.0f, 1.0f},
        math::vec3{-1.0f, 0.0f, 0.0f},
    };
    for (const math::vec3& d : directions)
    {
        const math::vec2 uv = rendering_engine::light_function_octahedral(d);
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
        check_direction(rendering_engine::light_function_octahedral_direction(uv), d);
    }
}

TEST_CASE("light functions: a directional light's layer repeats over its plane")
{
    const math::vec3 tangent{1.0f, 0.0f, 0.0f};
    const math::vec3 across{0.0f, 1.0f, 0.0f};
    const math::vec2 a =
        rendering_engine::light_function_plane_uv(math::vec3{2.5f, 7.5f, 3.0f}, tangent, across, 10.0f);
    CHECK(a.x == doctest::Approx(0.25f));
    CHECK(a.y == doctest::Approx(0.75f));
    // A tile further, and below the origin, the same place.
    const math::vec2 b =
        rendering_engine::light_function_plane_uv(math::vec3{-7.5f, 17.5f, -40.0f}, tangent, across, 10.0f);
    CHECK(b.x == doctest::Approx(0.25f));
    CHECK(b.y == doctest::Approx(0.75f));
}

TEST_CASE("light functions: the spot, point and directional lights that name one take a layer each, in order")
{
    // The atlas only reads whether a light names a function, so any
    // non-null pointer stands in for an instance here.
    const auto stand_in = std::shared_ptr<rendering_engine::material>(
        reinterpret_cast<rendering_engine::material*>(0x10), [](rendering_engine::material*) {});
    std::deque<light_proxy> storage;
    std::vector<const light_proxy*> lights;
    const auto add = [&](light_type type, bool function)
    {
        light_proxy& light = storage.emplace_back();
        light.type = type;
        if (function)
        {
            light.light_function = stand_in;
        }
        lights.push_back(&light);
        return &light;
    };
    const light_proxy* spot = add(light_type::spot, true);
    const light_proxy* plain = add(light_type::point, false);
    const light_proxy* rect = add(light_type::rect, true);
    const light_proxy* sun = add(light_type::directional, true);
    const light_proxy* point = add(light_type::point, true);

    rendering_engine::light_function_layers layers{2};
    layers.update(lights);
    CHECK(layers.layer_of(spot) == 0);
    CHECK(layers.layer_of(sun) == 1);
    CHECK(layers.layer_of(plain) == -1);
    CHECK(layers.layer_of(rect) == -1);
    // Past the capacity.
    CHECK(layers.layer_of(point) == -1);
    CHECK(layers.overflowed());

    rendering_engine::light_function_kind kind{};
    CHECK(rendering_engine::light_function_kind_of(*point, kind));
    CHECK(kind == rendering_engine::light_function_kind::point);
    CHECK_FALSE(rendering_engine::light_function_kind_of(*rect, kind));
}
