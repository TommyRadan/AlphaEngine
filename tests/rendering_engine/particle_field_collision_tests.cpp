// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>

#include <core/math/vec3.hpp>
#include <rendering_engine/particles/particle_field_collision.hpp>

namespace math = core::math;
namespace re = rendering_engine;

namespace
{
    // The ground plane y = 0 as a field: the distance is the height, the gradient +Y.
    re::particle_motion bounce_on_ground(re::particle_motion motion, float radius, float bounce, float friction)
    {
        const float reach = re::particle_field_reach(math::length(motion.velocity), 1.0f / 60.0f, 0.25f, radius);
        return re::particle_field_response(
            motion, radius, motion.position.y, math::vec3{0.0f, 1.0f, 0.0f}, reach, bounce, friction);
    }
} // namespace

TEST_CASE("particle field collision: a particle closer to a surface than its radius rests on it and bounces")
{
    const re::particle_motion falling{math::vec3{1.0f, 0.05f, 2.0f}, math::vec3{3.0f, -4.0f, 0.0f}};
    const re::particle_motion hit = bounce_on_ground(falling, 0.1f, 0.5f, 0.25f);
    // Pushed out to its radius along the gradient.
    CHECK(hit.position.x == doctest::Approx(1.0f));
    CHECK(hit.position.y == doctest::Approx(0.1f));
    CHECK(hit.position.z == doctest::Approx(2.0f));
    // Half the velocity into the surface kept, reversed; a quarter of the velocity along it lost.
    CHECK(hit.velocity.x == doctest::Approx(2.25f));
    CHECK(hit.velocity.y == doctest::Approx(2.0f));
    CHECK(hit.velocity.z == doctest::Approx(0.0f));
}

TEST_CASE("particle field collision: a particle clear of the surface, leaving it, or deep inside is left as it is")
{
    // Clear: its distance is its radius or more.
    const re::particle_motion clear{math::vec3{0.0f, 0.2f, 0.0f}, math::vec3{0.0f, -1.0f, 0.0f}};
    const re::particle_motion untouched = bounce_on_ground(clear, 0.1f, 0.5f, 0.25f);
    CHECK(untouched.position.y == doctest::Approx(0.2f));
    CHECK(untouched.velocity.y == doctest::Approx(-1.0f));

    // Leaving: pushed out, its velocity kept.
    const re::particle_motion rising{math::vec3{0.0f, 0.02f, 0.0f}, math::vec3{1.0f, 2.0f, 0.0f}};
    const re::particle_motion lifted = bounce_on_ground(rising, 0.1f, 0.5f, 0.25f);
    CHECK(lifted.position.y == doctest::Approx(0.1f));
    CHECK(lifted.velocity.x == doctest::Approx(1.0f));
    CHECK(lifted.velocity.y == doctest::Approx(2.0f));

    // Deeper than a step's travel or a cell: spawned inside, left alone.
    const re::particle_motion buried{math::vec3{0.0f, -2.0f, 0.0f}, math::vec3{0.0f, -1.0f, 0.0f}};
    const re::particle_motion kept = bounce_on_ground(buried, 0.1f, 0.5f, 0.25f);
    CHECK(kept.position.y == doctest::Approx(-2.0f));
    CHECK(kept.velocity.y == doctest::Approx(-1.0f));

    // Just under the surface, within a cell: pushed back out.
    const re::particle_motion sunk{math::vec3{0.0f, -0.2f, 0.0f}, math::vec3{0.0f, -1.0f, 0.0f}};
    const re::particle_motion surfaced = bounce_on_ground(sunk, 0.1f, 0.0f, 0.0f);
    CHECK(surfaced.position.y == doctest::Approx(0.1f));
    CHECK(surfaced.velocity.y == doctest::Approx(0.0f));
}

TEST_CASE("particle field collision: the reach grows with a step's travel and is at least a cell")
{
    CHECK(re::particle_field_reach(0.0f, 1.0f / 60.0f, 0.25f, 0.1f) == doctest::Approx(0.35f));
    CHECK(re::particle_field_reach(30.0f, 1.0f / 60.0f, 0.25f, 0.1f) == doctest::Approx(1.1f));
}

TEST_CASE("particle field collision: a sphere's field bounces a particle along its normal")
{
    // A sphere of radius 1 at the origin: the distance is |p| - 1, the gradient p / |p|.
    const math::vec3 p{0.6f, 0.8f, 0.0f};
    const re::particle_motion motion{p * 1.02f, math::vec3{-0.6f, -0.8f, 0.0f}};
    const float gap = math::length(motion.position) - 1.0f;
    const re::particle_motion hit =
        re::particle_field_response(motion, 0.05f, gap, math::normalize(motion.position), 1.0f, 1.0f, 0.0f);
    CHECK(math::length(hit.position) == doctest::Approx(1.05f));
    // A head-on hit with a bounce of 1 reverses it.
    CHECK(hit.velocity.x == doctest::Approx(0.6f));
    CHECK(hit.velocity.y == doctest::Approx(0.8f));
}
