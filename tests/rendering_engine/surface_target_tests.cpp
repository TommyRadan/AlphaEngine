// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/passes/surface_target.hpp>

namespace math = core::math;

TEST_CASE("surface target: a normal survives its octahedral encoding")
{
    const std::vector<math::vec3> normals{
        math::vec3{0.0f, 0.0f, 1.0f},
        math::vec3{0.0f, 0.0f, -1.0f},
        math::vec3{1.0f, 0.0f, 0.0f},
        math::vec3{0.0f, -1.0f, 0.0f},
        math::normalize(math::vec3{0.3f, -0.8f, 0.4f}),
        math::normalize(math::vec3{-0.6f, 0.2f, -0.7f}),
        math::normalize(math::vec3{0.5f, 0.5f, -0.1f}),
    };
    for (const math::vec3& n : normals)
    {
        const math::vec2 encoded = rendering_engine::encode_surface_normal(n);
        CHECK(encoded.x >= 0.0f);
        CHECK(encoded.x <= 1.0f);
        CHECK(encoded.y >= 0.0f);
        CHECK(encoded.y <= 1.0f);
        const math::vec3 back = rendering_engine::decode_surface_normal(encoded);
        CHECK(back.x == doctest::Approx(n.x).epsilon(1e-5));
        CHECK(back.y == doctest::Approx(n.y).epsilon(1e-5));
        CHECK(back.z == doctest::Approx(n.z).epsilon(1e-5));
    }
    // Straight up is the layout's centre.
    const math::vec2 up = rendering_engine::encode_surface_normal(math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(up.x == doctest::Approx(0.5f));
    CHECK(up.y == doctest::Approx(0.5f));
}

TEST_CASE("surface target: a texel holds its surface's normal and roughness, the clear value none")
{
    const math::vec3 normal = math::normalize(math::vec3{0.2f, 0.9f, -0.3f});
    const math::vec4 texel = rendering_engine::encode_surface(normal, 0.35f);
    CHECK(texel.w == 1.0f);
    const rendering_engine::decoded_surface surface = rendering_engine::decode_surface(texel);
    CHECK(surface.drawn);
    CHECK(surface.roughness == doctest::Approx(0.35f));
    CHECK(math::dot(surface.normal, normal) == doctest::Approx(1.0f));

    // A roughness past the range is clamped.
    CHECK(rendering_engine::encode_surface(normal, 1.7f).z == 1.0f);

    const auto& clear = rendering_engine::no_surface;
    const rendering_engine::decoded_surface none =
        rendering_engine::decode_surface(math::vec4{clear[0], clear[1], clear[2], clear[3]});
    CHECK_FALSE(none.drawn);
    CHECK(none.roughness == 1.0f);
}
