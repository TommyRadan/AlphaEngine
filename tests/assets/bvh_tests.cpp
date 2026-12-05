// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include <assets/bvh.hpp>
#include <core/math/math.hpp>

namespace
{
    namespace math = core::math;

    // A small linear congruential generator, so the tests' scenes are the
    // same on every run and platform.
    struct lcg
    {
        uint32_t state{12345u};

        float next()
        {
            state = state * 1664525u + 1013904223u;
            return static_cast<float>(state >> 8) / static_cast<float>(1u << 24);
        }
    };

    std::optional<assets::bvh_hit> brute_force(const std::vector<assets::bvh_triangle>& triangles,
                                               const math::vec3& origin,
                                               const math::vec3& direction)
    {
        assets::bvh one;
        one.nodes.push_back(
            assets::bvh_node{math::vec3{-1e9f}, math::vec3{1e9f}, 0, static_cast<uint32_t>(triangles.size())});
        for (uint32_t i = 0; i < triangles.size(); ++i)
        {
            one.triangles.push_back(i);
        }
        return assets::intersect_bvh(one, triangles, origin, direction, 0.0f, 1e9f);
    }
} // namespace

TEST_CASE("bvh: a bvh finds the triangle a brute-force search finds, and builds the same every time")
{
    lcg random;
    std::vector<assets::bvh_triangle> triangles;
    for (int i = 0; i < 300; ++i)
    {
        const math::vec3 centre{
            random.next() * 20.0f - 10.0f, random.next() * 20.0f - 10.0f, random.next() * 20.0f - 10.0f};
        assets::bvh_triangle t;
        t.a = centre + math::vec3{random.next(), random.next(), random.next()};
        t.b = centre + math::vec3{random.next(), random.next(), random.next()};
        t.c = centre + math::vec3{random.next(), random.next(), random.next()};
        triangles.push_back(t);
    }
    const assets::bvh tree = assets::build_bvh(triangles);
    REQUIRE_FALSE(tree.nodes.empty());
    CHECK(tree.triangles.size() == triangles.size());
    const assets::bvh again = assets::build_bvh(triangles);
    CHECK(again.triangles == tree.triangles);
    CHECK(again.nodes.size() == tree.nodes.size());

    int hits = 0;
    for (int ray = 0; ray < 500; ++ray)
    {
        const math::vec3 origin{
            random.next() * 30.0f - 15.0f, random.next() * 30.0f - 15.0f, random.next() * 30.0f - 15.0f};
        // Aimed at a triangle's centre, so most rays meet something.
        const assets::bvh_triangle& aim = triangles[static_cast<std::size_t>(random.next() * 299.0f)];
        const math::vec3 direction = math::normalize((aim.a + aim.b + aim.c) / 3.0f - origin);
        const std::optional<assets::bvh_hit> walked =
            assets::intersect_bvh(tree, triangles, origin, direction, 0.0f, 1e9f);
        const std::optional<assets::bvh_hit> expected = brute_force(triangles, origin, direction);
        REQUIRE(walked.has_value() == expected.has_value());
        if (walked.has_value())
        {
            ++hits;
            CHECK(walked->triangle == expected->triangle);
            CHECK(walked->distance == doctest::Approx(expected->distance));
        }
    }
    CHECK(hits > 250);
}

TEST_CASE("bvh: empty input and triangles that are not finite build no tree to trip on")
{
    CHECK(assets::build_bvh({}).nodes.empty());
    CHECK_FALSE(assets::intersect_bvh(assets::bvh{}, {}, math::vec3{0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, 0.0f, 1e9f)
                    .has_value());

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::vector<assets::bvh_triangle> triangles{
        {math::vec3{nan, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}},
        {math::vec3{2.0f, -1.0f, -1.0f}, math::vec3{2.0f, 1.0f, -1.0f}, math::vec3{2.0f, 0.0f, 1.0f}},
        {math::vec3{0.0f}, math::vec3{inf, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}}};
    const assets::bvh tree = assets::build_bvh(triangles);
    REQUIRE(tree.triangles.size() == 1);
    CHECK(tree.triangles[0] == 1u);
    const std::optional<assets::bvh_hit> hit =
        assets::intersect_bvh(tree, triangles, math::vec3{0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, 0.0f, 1e9f);
    REQUIRE(hit.has_value());
    CHECK(hit->triangle == 1u);
    CHECK(hit->distance == doctest::Approx(2.0f));
}

TEST_CASE("bvh: identical, coplanar and axis-aligned triangles are found by rays along the axes")
{
    // A floor of coplanar triangles (flat boxes), a stack of identical ones
    // (one centroid), all met by rays with zero direction components.
    std::vector<assets::bvh_triangle> triangles;
    for (int x = 0; x < 8; ++x)
    {
        for (int y = 0; y < 8; ++y)
        {
            const math::vec3 corner{static_cast<float>(x), static_cast<float>(y), 0.0f};
            triangles.push_back({corner, corner + math::vec3{1.0f, 0.0f, 0.0f}, corner + math::vec3{0.0f, 1.0f, 0.0f}});
        }
    }
    for (int i = 0; i < 20; ++i)
    {
        triangles.push_back(
            {math::vec3{20.0f, 0.0f, -1.0f}, math::vec3{20.0f, 1.0f, -1.0f}, math::vec3{20.0f, 0.0f, 1.0f}});
    }
    const assets::bvh tree = assets::build_bvh(triangles);
    CHECK(tree.triangles.size() == triangles.size());
    for (int x = 0; x < 8; ++x)
    {
        const math::vec3 origin{static_cast<float>(x) + 0.2f, 3.2f, 5.0f};
        const std::optional<assets::bvh_hit> down =
            assets::intersect_bvh(tree, triangles, origin, math::vec3{0.0f, 0.0f, -1.0f}, 0.0f, 1e9f);
        REQUIRE(down.has_value());
        CHECK(down->distance == doctest::Approx(5.0f));
        CHECK(down->triangle == brute_force(triangles, origin, math::vec3{0.0f, 0.0f, -1.0f})->triangle);
    }
    const std::optional<assets::bvh_hit> along =
        assets::intersect_bvh(tree, triangles, math::vec3{10.0f, 0.2f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, 0.0f, 1e9f);
    REQUIRE(along.has_value());
    CHECK(along->distance == doctest::Approx(10.0f));
    CHECK(along->triangle >= 64u);
}

TEST_CASE("bvh: no leaf lies deeper than the bound, and a capped tree still finds every hit")
{
    // Triangles at exponentially spaced places, which the surface area
    // heuristic peels off one at a time: an unbalanced chain without a cap.
    std::vector<assets::bvh_triangle> triangles;
    for (int i = 0; i < 120; ++i)
    {
        const float x = std::ldexp(1.0f, i % 60) * (i < 60 ? 1.0f : -1.0f);
        triangles.push_back({math::vec3{x, -1.0f, -1.0f}, math::vec3{x, 1.0f, -1.0f}, math::vec3{x, 0.0f, 1.0f}});
    }
    const assets::bvh free = assets::build_bvh(triangles);
    CHECK(free.depth <= assets::bvh_default_max_depth);

    assets::bvh_options shallow;
    shallow.max_depth = 4;
    const assets::bvh capped = assets::build_bvh(triangles, shallow);
    CHECK(capped.depth <= 4u);
    for (const float y : {-0.5f, 0.0f, 0.5f})
    {
        const math::vec3 origin{0.5f, y, 0.0f};
        for (const math::vec3& direction : {math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{-1.0f, 0.0f, 0.0f}})
        {
            const std::optional<assets::bvh_hit> expected = brute_force(triangles, origin, direction);
            const std::optional<assets::bvh_hit> found =
                assets::intersect_bvh(capped, triangles, origin, direction, 0.0f, 1e9f);
            REQUIRE(found.has_value() == expected.has_value());
            if (found.has_value())
            {
                CHECK(found->triangle == expected->triangle);
            }
        }
    }
}
