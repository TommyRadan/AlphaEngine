// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/audio_occlusion.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <tests/runtime/physics_fixture.hpp>

namespace
{
    namespace math = core::math;

    const math::vec3 k_listener{0.0f, 0.0f, 0.0f};
    const math::vec3 k_source{10.0f, 0.0f, 0.0f};
    constexpr float k_radius = 0.3f;
    constexpr std::uint32_t k_all = runtime::physics::world::all_layers;

    // A thin wall across x = 5, spanning y from @p y_min to 3 and z from -3 to 3, on @p layer.
    void add_wall(tests::physics_fixture& fixture,
                  float y_min,
                  std::uint32_t layer = 0,
                  const math::dvec3& offset = math::dvec3{})
    {
        const float half_y = (3.0f - y_min) * 0.5f;
        fixture.add_box(offset + math::dvec3{5.0, y_min + half_y, 0.0}, math::vec3{0.1f, half_y, 3.0f}, layer);
    }
} // namespace

TEST_CASE("audio occlusion: an open line of sight is not occluded, a wall across it fully")
{
    tests::physics_fixture open;
    open.step(tests::physics_fixture::step_seconds);
    CHECK(runtime::occlusion_amount(open.world, k_listener, k_source, k_radius, k_all, {}) == 0.0f);

    tests::physics_fixture walled;
    add_wall(walled, -3.0f);
    walled.step(tests::physics_fixture::step_seconds);
    CHECK(runtime::occlusion_amount(walled.world, k_listener, k_source, k_radius, k_all, {}) == 1.0f);
    // A source at the listener is never occluded.
    CHECK(runtime::occlusion_amount(walled.world, k_listener, k_listener, k_radius, k_all, {}) == 0.0f);
}

TEST_CASE("audio occlusion: a wall that covers part of the source occludes it partly")
{
    // The rays cross x = 5 at y = 0 (the direct one and the two off in z), +0.15 and -0.15. A wall from y = -0.05
    // up blocks four of the five; one from y = 0.05 up blocks only the ray aimed off the source towards +y.
    tests::physics_fixture most;
    add_wall(most, -0.05f);
    most.step(tests::physics_fixture::step_seconds);
    CHECK(runtime::occlusion_amount(most.world, k_listener, k_source, k_radius, k_all, {}) == doctest::Approx(0.8f));

    tests::physics_fixture edge;
    add_wall(edge, 0.05f);
    edge.step(tests::physics_fixture::step_seconds);
    CHECK(runtime::occlusion_amount(edge.world, k_listener, k_source, k_radius, k_all, {}) == doctest::Approx(0.2f));
}

TEST_CASE("audio occlusion: a wall 100 km from the origin occludes as much as one at it")
{
    // The partly covering walls of the case above, moved 100 km out with the listener and the source.
    const math::dvec3 offset{100000.37, -100000.81, 0.0};
    const math::dvec3 listener = offset + math::dvec3{k_listener};
    const math::dvec3 source = offset + math::dvec3{k_source};
    tests::physics_fixture most;
    add_wall(most, -0.05f, 0, offset);
    most.step(tests::physics_fixture::step_seconds);
    CHECK(runtime::occlusion_amount(most.world, listener, source, k_radius, k_all, {}) == doctest::Approx(0.8f));

    tests::physics_fixture edge;
    add_wall(edge, 0.05f, 0, offset);
    edge.step(tests::physics_fixture::step_seconds);
    CHECK(runtime::occlusion_amount(edge.world, listener, source, k_radius, k_all, {}) == doctest::Approx(0.2f));
}

TEST_CASE("audio occlusion: the listener's and the source's own bodies, and layers left out of the mask, block none")
{
    tests::physics_fixture fixture;
    // The listener stands inside a body of its own, as a character does, and the source has a collider.
    runtime::physics::collider_state& own = fixture.add_box(k_listener, math::vec3{0.5f, 0.5f, 1.0f});
    runtime::physics::collider_state& radio = fixture.add_box(k_source, math::vec3{0.4f, 0.4f, 0.4f});
    add_wall(fixture, -3.0f, 3);
    fixture.step(tests::physics_fixture::step_seconds);

    const runtime::node* both[] = {own.owner, radio.owner};
    CHECK(runtime::occlusion_amount(fixture.world, k_listener, k_source, k_radius, k_all, both) == 1.0f);
    // Leaving the wall's layer out of the mask, nothing blocks.
    CHECK(runtime::occlusion_amount(fixture.world, k_listener, k_source, k_radius, k_all & ~(1u << 3), both) == 0.0f);
    // Without the listener's own body ignored, it blocks every ray.
    CHECK(runtime::occlusion_amount(fixture.world, k_listener, k_source, k_radius, k_all & ~(1u << 3), {}) == 1.0f);
}

TEST_CASE("audio occlusion: a source's occlusion turns it down in decibels and its cutoff down in octaves")
{
    const runtime::occlusion_shaping open = runtime::shape_occlusion(0.0f, -12.0f, 800.0f);
    CHECK(open.gain == 1.0f);
    CHECK(open.cutoff == doctest::Approx(20000.0f));
    const runtime::occlusion_shaping closed = runtime::shape_occlusion(1.0f, -12.0f, 800.0f);
    CHECK(20.0f * std::log10(closed.gain) == doctest::Approx(-12.0f));
    CHECK(closed.cutoff == doctest::Approx(800.0f));
    // Halfway: half the decibels, and the cutoff halfway in octaves.
    const runtime::occlusion_shaping half = runtime::shape_occlusion(0.5f, -12.0f, 800.0f);
    CHECK(20.0f * std::log10(half.gain) == doctest::Approx(-6.0f));
    CHECK(half.cutoff == doctest::Approx(std::sqrt(20000.0f * 800.0f)));
}

TEST_CASE("audio occlusion: a source eases towards its occlusion, and eases open when it leaves occlusion off")
{
    runtime::audio_source_component::config settings;
    settings.spatial = true;
    settings.occlusion_time = 0.1f;
    runtime::audio_source_component source{settings};
    source.apply_occlusion(1.0f, 0.1f);
    CHECK(source.occlusion_amount() == doctest::Approx(1.0f - std::exp(-1.0f)));
    source.apply_occlusion(1.0f, 10.0f);
    CHECK(source.occlusion_amount() == 1.0f);

    source.set_occlusion(false, -12.0f, 800.0f, 0.3f, k_all, 0.0f);
    source.apply_occlusion(1.0f, 0.0f);
    CHECK(source.occlusion_amount() == 0.0f);
}
