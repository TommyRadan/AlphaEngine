// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>

#include <core/math/math.hpp>

namespace math = core::math;

namespace
{
    constexpr float field_of_view = 1.1f;
    constexpr float aspect = 1.6f;
    constexpr float near_z = 0.5f;
    constexpr float far_z = 20000.0f;

    // The depth the rasteriser stores for the point @p distance along the view axis.
    float stored_depth(const math::mat4& projection, float distance)
    {
        const math::vec4 clip = projection * math::vec4{0.3f * distance, -0.2f * distance, -distance, 1.0f};
        return clip.z / clip.w;
    }

    math::sphere ball(float distance)
    {
        return math::sphere{math::vec3{0.0f, 0.0f, -distance}, 0.1f};
    }
} // namespace

TEST_CASE("projection: the forward perspective maps the near plane to 0 and the far plane to 1")
{
    const math::mat4 projection = math::perspective(field_of_view, aspect, near_z, far_z);
    CHECK(stored_depth(projection, near_z) == doctest::Approx(0.0f));
    CHECK(stored_depth(projection, far_z) == doctest::Approx(1.0f));
}

TEST_CASE("projection: the reversed perspective maps the near plane to 1 and the far plane to 0")
{
    const math::mat4 projection = math::perspective_reversed(field_of_view, aspect, near_z, far_z);
    CHECK(stored_depth(projection, near_z) == doctest::Approx(1.0f));
    CHECK(std::abs(stored_depth(projection, far_z)) < 1e-9f);
    CHECK(stored_depth(projection, 10.0f) > stored_depth(projection, 11.0f));
}

TEST_CASE("projection: the reversed perspective draws the picture of the forward one")
{
    const math::mat4 forward = math::perspective(field_of_view, aspect, near_z, far_z);
    const math::mat4 reversed = math::perspective_reversed(field_of_view, aspect, near_z, far_z);
    const math::mat4 infinite = math::perspective_reversed_infinite(field_of_view, aspect, near_z);
    const math::vec4 point{3.0f, -2.0f, -17.0f, 1.0f};
    const math::vec4 expected = forward * point;
    for (const math::mat4& projection : {reversed, infinite})
    {
        const math::vec4 clip = projection * point;
        CHECK(clip.x == expected.x);
        CHECK(clip.y == expected.y);
        CHECK(clip.w == expected.w);
    }
}

TEST_CASE("projection: the infinite reversed perspective maps the near plane to 1 and infinity to 0")
{
    const math::mat4 projection = math::perspective_reversed_infinite(field_of_view, aspect, near_z);
    CHECK(stored_depth(projection, near_z) == 1.0f);
    CHECK(stored_depth(projection, 1e6f) == doctest::Approx(near_z / 1e6f));

    // A direction is a point at infinity.
    const math::vec4 clip = projection * math::vec4{0.0f, 0.0f, -1.0f, 0.0f};
    CHECK(clip.z == 0.0f);
    CHECK(clip.w == 1.0f);

    // It is the limit of a far plane moved out.
    const math::mat4 distant = math::perspective_reversed(field_of_view, aspect, near_z, 1e12f);
    CHECK(stored_depth(distant, 1000.0f) == doctest::Approx(stored_depth(projection, 1000.0f)));
}

TEST_CASE("projection: the reversed orthographic projection maps the near plane to 1 and the far plane to 0")
{
    const math::mat4 projection = math::ortho_reversed(-4.0f, 4.0f, -3.0f, 3.0f, near_z, far_z);
    CHECK(stored_depth(projection, near_z) == doctest::Approx(1.0f));
    CHECK(std::abs(stored_depth(projection, far_z)) < 1e-6f);
    CHECK(stored_depth(projection, 0.5f * (near_z + far_z)) == doctest::Approx(0.5f));
}

TEST_CASE("projection: reversed float depth tells near surfaces apart at every distance")
{
    // The step between neighbouring depths, as a distance: it stays in proportion to the distance, where the
    // forward projection's grows with its square.
    const math::mat4 projection = math::perspective_reversed_infinite(field_of_view, aspect, near_z);
    for (const float distance : {1.0f, 1000.0f, 100000.0f})
    {
        CAPTURE(distance);
        const float depth = stored_depth(projection, distance);
        const float next = std::nextafter(depth, 0.0f);
        CHECK(near_z / next - near_z / depth < 2e-7f * distance);
    }
}

TEST_CASE("projection: a frustum culls alike whichever way its depth runs")
{
    const math::frustum forward =
        math::frustum::from_view_projection(math::perspective(field_of_view, aspect, near_z, 100.0f));
    const math::frustum reversed =
        math::frustum::from_view_projection(math::perspective_reversed(field_of_view, aspect, near_z, 100.0f));
    for (const float distance : {-5.0f, 0.2f, 0.45f, 1.0f, 50.0f, 100.05f, 101.0f})
    {
        CAPTURE(distance);
        CHECK(forward.intersects(ball(distance)) == reversed.intersects(ball(distance)));
    }
    CHECK(reversed.intersects(ball(1.0f)));
    CHECK_FALSE(reversed.intersects(ball(0.2f)));
    CHECK_FALSE(reversed.intersects(ball(101.0f)));
}

TEST_CASE("projection: a frustum without a far plane keeps everything ahead of the near one")
{
    const math::frustum frustum =
        math::frustum::from_view_projection(math::perspective_reversed_infinite(field_of_view, aspect, near_z));
    CHECK(frustum.intersects(ball(1.0f)));
    CHECK(frustum.intersects(ball(1e7f)));
    CHECK_FALSE(frustum.intersects(ball(0.2f)));
    CHECK_FALSE(frustum.intersects(ball(-10.0f)));

    const math::vec3 centre{0.0f, 0.0f, -1e6f};
    const math::vec3 extent{1.0f, 1.0f, 1.0f};
    CHECK(frustum.intersects(math::aabb{centre - extent, centre + extent}));
    const math::vec3 behind{0.0f, 0.0f, 10.0f};
    CHECK_FALSE(frustum.intersects(math::aabb{behind - extent, behind + extent}));
}
