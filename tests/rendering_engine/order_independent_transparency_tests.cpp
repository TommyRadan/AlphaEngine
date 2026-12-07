// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <initializer_list>
#include <limits>

#include <core/math/vec3.hpp>
#include <rendering_engine/passes/order_independent_transparency.hpp>

using core::math::vec3;
using rendering_engine::order_independent_accumulate;
using rendering_engine::order_independent_composite;
using rendering_engine::order_independent_optical_depth;
using rendering_engine::order_independent_pixel;
using rendering_engine::order_independent_transparency;
using rendering_engine::order_independent_weight;

namespace
{
    // @p surface blended over @p background as straight alpha does, back to front.
    vec3 over(const vec3& background, const vec3& color, float alpha)
    {
        return color * alpha + background * (1.0f - alpha);
    }

    void check_near(const vec3& a, const vec3& b, float epsilon = 1e-5f)
    {
        CHECK(a.x == doctest::Approx(b.x).epsilon(epsilon));
        CHECK(a.y == doctest::Approx(b.y).epsilon(epsilon));
        CHECK(a.z == doctest::Approx(b.z).epsilon(epsilon));
    }
} // namespace

TEST_CASE("order-independent transparency: the weight falls with depth within its bounds and scales with opacity")
{
    float previous = order_independent_weight(1.0f, 0.0f);
    CHECK(previous == doctest::Approx(rendering_engine::order_independent_max_weight));
    float depth = 1.0f;
    for (int step = 0; step < 19; ++step)
    {
        const float weight = order_independent_weight(1.0f, depth);
        CHECK(weight <= previous);
        CHECK(weight >= rendering_engine::order_independent_min_weight);
        CHECK(weight <= rendering_engine::order_independent_max_weight);
        previous = weight;
        depth *= 1.5f;
    }
    CHECK(order_independent_weight(1.0f, 1.0e6f) == doctest::Approx(rendering_engine::order_independent_min_weight));

    // Between the bounds the nearer of two surfaces weighs more.
    CHECK(order_independent_weight(1.0f, 10.0f) > order_independent_weight(1.0f, 20.0f));
    CHECK(order_independent_weight(0.5f, 10.0f) == doctest::Approx(0.5f * order_independent_weight(1.0f, 10.0f)));
    CHECK(order_independent_weight(0.0f, 10.0f) == 0.0f);
}

TEST_CASE("order-independent transparency: the optical depth sums to the product of the transparencies")
{
    CHECK(order_independent_optical_depth(0.0f) == 0.0f);
    CHECK(order_independent_optical_depth(0.5f) == doctest::Approx(-std::log(0.5f)));

    // An opaque surface's is finite, and leaves the least transparency.
    const float opaque = order_independent_optical_depth(1.0f);
    CHECK(std::isfinite(opaque));
    order_independent_pixel pixel{};
    pixel.optical_depth = opaque;
    CHECK(order_independent_transparency(pixel) ==
          doctest::Approx(rendering_engine::order_independent_min_transparency));

    pixel.optical_depth = order_independent_optical_depth(0.25f) + order_independent_optical_depth(0.6f);
    CHECK(order_independent_transparency(pixel) == doctest::Approx(0.75f * 0.4f));
    CHECK(order_independent_transparency(order_independent_pixel{}) == 1.0f);
}

TEST_CASE("order-independent transparency: a pixel no surface covered keeps the background")
{
    const vec3 background{0.2f, 0.4f, 0.6f};
    check_near(order_independent_composite(order_independent_pixel{}, background), background);
}

TEST_CASE("order-independent transparency: one surface composites as straight alpha blending does")
{
    const vec3 background{0.2f, 0.4f, 0.6f};
    const vec3 color{1.0f, 0.5f, 0.0f};
    for (const float alpha : {0.1f, 0.5f, 0.9f, 1.0f})
    {
        const order_independent_pixel pixel = order_independent_accumulate({}, color, alpha, 7.0f);
        // An opaque surface still lets the least transparency of the
        // background through.
        const float epsilon = alpha < 1.0f ? 1e-5f : 1e-3f;
        check_near(order_independent_composite(pixel, background), over(background, color, alpha), epsilon);
    }
}

TEST_CASE("order-independent transparency: surfaces of one colour composite as sorted blending does")
{
    const vec3 background{0.0f, 0.0f, 1.0f};
    const vec3 color{0.8f, 0.2f, 0.1f};
    order_independent_pixel pixel{};
    pixel = order_independent_accumulate(pixel, color, 0.3f, 4.0f);
    pixel = order_independent_accumulate(pixel, color, 0.6f, 12.0f);
    pixel = order_independent_accumulate(pixel, color, 0.5f, 30.0f);
    const vec3 sorted = over(over(over(background, color, 0.5f), color, 0.6f), color, 0.3f);
    check_near(order_independent_composite(pixel, background), sorted);
}

TEST_CASE("order-independent transparency: the result does not depend on the drawing order")
{
    const vec3 background{0.1f, 0.1f, 0.1f};
    const vec3 red{1.0f, 0.0f, 0.0f};
    const vec3 green{0.0f, 1.0f, 0.0f};
    const vec3 blue{0.0f, 0.0f, 1.0f};
    order_independent_pixel forward{};
    forward = order_independent_accumulate(forward, red, 0.4f, 3.0f);
    forward = order_independent_accumulate(forward, green, 0.5f, 9.0f);
    forward = order_independent_accumulate(forward, blue, 0.7f, 27.0f);
    order_independent_pixel backward{};
    backward = order_independent_accumulate(backward, blue, 0.7f, 27.0f);
    backward = order_independent_accumulate(backward, green, 0.5f, 9.0f);
    backward = order_independent_accumulate(backward, red, 0.4f, 3.0f);
    check_near(order_independent_composite(forward, background), order_independent_composite(backward, background));

    // Coverage is exact: the background shows through the product of the
    // transparencies.
    CHECK(order_independent_transparency(forward) == doctest::Approx(0.6f * 0.5f * 0.3f));

    // The nearest surface outweighs the others in the average, as it
    // would in front of them when sorted.
    const vec3 result = order_independent_composite(forward, background);
    CHECK(result.x > result.y);
    CHECK(result.x > result.z);
}

TEST_CASE("order-independent transparency: an opaque surface hides the background")
{
    const vec3 background{0.3f, 0.3f, 0.3f};
    const vec3 color{0.0f, 1.0f, 0.0f};
    order_independent_pixel pixel{};
    pixel = order_independent_accumulate(pixel, color, 1.0f, 5.0f);
    CHECK(order_independent_transparency(pixel) <= rendering_engine::order_independent_min_transparency * 1.001f);
    const vec3 result = order_independent_composite(pixel, background);
    CHECK(result.x == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(result.y == doctest::Approx(1.0f).epsilon(1e-3));
    CHECK(result.z == doctest::Approx(0.0f).epsilon(1e-3));
}

TEST_CASE("order-independent transparency: an overflowed sum reads as white over the background")
{
    const float infinity = std::numeric_limits<float>::infinity();
    order_independent_pixel pixel{};
    pixel.accumulation = {infinity, 1.0f, 1.0f, infinity};
    pixel.optical_depth = -std::log(0.5f);
    const vec3 background{0.0f, 0.0f, 0.0f};
    check_near(order_independent_composite(pixel, background), vec3{0.5f, 0.5f, 0.5f});
}
