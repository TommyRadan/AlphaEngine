// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/lighting/reflection_probes.hpp>
#include <rendering_engine/render_world.hpp>

namespace
{
    using core::math::vec2;
    using core::math::vec3;

    rendering_engine::reflection_probe_proxy_handle handle(uint32_t index)
    {
        rendering_engine::reflection_probe_proxy_handle h{};
        h.index = index;
        h.generation = 1;
        return h;
    }

    // Captures every face of whatever the schedule asks for next, and
    // returns the probe it finished.
    rendering_engine::reflection_probe_proxy_handle capture_one_probe(rendering_engine::reflection_probe_schedule& s)
    {
        rendering_engine::reflection_probe_proxy_handle finished{};
        for (uint32_t face = 0; face < rendering_engine::reflection_probe_faces; ++face)
        {
            const std::optional<rendering_engine::reflection_probe_capture> next = s.next();
            REQUIRE(next.has_value());
            CHECK(next->face == face);
            CHECK(next->last_face() == (face + 1 == rendering_engine::reflection_probe_faces));
            s.captured(*next);
            finished = next->probe;
        }
        return finished;
    }
} // namespace

TEST_CASE("reflection probes: the octahedral layout stores every direction and gives it back")
{
    for (int i = 0; i < 400; ++i)
    {
        // A spread of directions over the whole sphere, the poles and the
        // folded lower half included.
        const float theta = std::acos(1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 400.0f);
        const float phi = static_cast<float>(i) * 2.39996323f;
        const vec3 direction{std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta)};
        const vec2 uv = rendering_engine::octahedral_encode(direction);
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
        const vec3 back = rendering_engine::octahedral_decode(uv);
        CHECK(core::math::dot(back, direction) == doctest::Approx(1.0f).epsilon(1e-4));
    }
    // The upward pole sits in the middle, the downward one at the corners.
    const vec2 up = rendering_engine::octahedral_encode(vec3{0.0f, 0.0f, 1.0f});
    CHECK(up.x == doctest::Approx(0.5f));
    CHECK(up.y == doctest::Approx(0.5f));
    const vec3 down = rendering_engine::octahedral_decode(vec2{0.0f, 0.0f});
    CHECK(down.z == doctest::Approx(-1.0f));
}

TEST_CASE("reflection probes: a reflection is projected onto the box it stands in")
{
    const vec3 half{2.0f, 3.0f, 1.0f};

    // From the centre the direction is unchanged.
    const vec3 straight = rendering_engine::box_project(vec3{0.0f, 0.0f, 0.0f}, vec3{1.0f, 0.0f, 0.0f}, half);
    CHECK(straight.x == doctest::Approx(1.0f));

    // From off-centre, looking at the +x wall, the direction from the centre
    // to where the ray meets the wall: the point (2, 1, 0).
    const vec3 projected = rendering_engine::box_project(vec3{0.0f, 1.0f, 0.0f}, vec3{1.0f, 0.0f, 0.0f}, half);
    const vec3 expected = core::math::normalize(vec3{2.0f, 1.0f, 0.0f});
    CHECK(projected.x == doctest::Approx(expected.x));
    CHECK(projected.y == doctest::Approx(expected.y));
    CHECK(projected.z == doctest::Approx(0.0f));

    // A diagonal ray leaves through the nearer face: the ceiling, z = 1.
    const vec3 up =
        rendering_engine::box_project(vec3{0.0f, 0.0f, 0.5f}, core::math::normalize(vec3{1.0f, 0.0f, 1.0f}), half);
    const vec3 ceiling = core::math::normalize(vec3{0.5f, 0.0f, 1.0f});
    CHECK(up.x == doctest::Approx(ceiling.x));
    CHECK(up.z == doctest::Approx(ceiling.z));

    // Outside the box nothing is corrected.
    const vec3 outside = rendering_engine::box_project(vec3{5.0f, 0.0f, 0.0f}, vec3{0.0f, 1.0f, 0.0f}, half);
    CHECK(outside.y == doctest::Approx(1.0f));
}

TEST_CASE("reflection probes: a probe fades over its blend band to nothing at its faces")
{
    const vec3 half{2.0f, 2.0f, 2.0f};
    CHECK(rendering_engine::reflection_probe_influence(vec3{0.0f, 0.0f, 0.0f}, half, 0.5f) == 1.0f);
    CHECK(rendering_engine::reflection_probe_influence(vec3{1.5f, 0.0f, 0.0f}, half, 0.5f) == doctest::Approx(1.0f));
    CHECK(rendering_engine::reflection_probe_influence(vec3{1.75f, 0.0f, 0.0f}, half, 0.5f) == doctest::Approx(0.5f));
    CHECK(rendering_engine::reflection_probe_influence(vec3{0.0f, 2.0f, 0.0f}, half, 0.5f) == doctest::Approx(0.0f));
    CHECK(rendering_engine::reflection_probe_influence(vec3{0.0f, 0.0f, 2.5f}, half, 0.5f) == 0.0f);
    // Without a band the whole box counts in full.
    CHECK(rendering_engine::reflection_probe_influence(vec3{1.99f, 0.0f, 0.0f}, half, 0.0f) == 1.0f);
}

TEST_CASE("reflection probes: world to box space undoes the pose and leaves the scale out")
{
    const core::math::mat4 world = core::math::translate(core::math::mat4{1.0f}, vec3{4.0f, -2.0f, 1.0f}) *
                                   core::math::rotate(core::math::mat4{1.0f}, 0.7f, vec3{0.0f, 0.0f, 1.0f}) *
                                   core::math::scale(core::math::mat4{1.0f}, vec3{3.0f, 3.0f, 3.0f});
    const core::math::mat4 local = rendering_engine::reflection_probe_world_to_local(world);
    // The probe's centre maps to the origin.
    const core::math::vec4 centre = local * core::math::vec4{4.0f, -2.0f, 1.0f, 1.0f};
    CHECK(centre.x == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(centre.y == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(centre.z == doctest::Approx(0.0f).epsilon(1e-5));
    // A point one unit along the probe's rotated x axis is one unit along
    // the box's x, whatever the scale.
    const core::math::vec4 along = local * core::math::vec4{4.0f + std::cos(0.7f), -2.0f + std::sin(0.7f), 1.0f, 1.0f};
    CHECK(along.x == doctest::Approx(1.0f));
    CHECK(along.y == doctest::Approx(0.0f).epsilon(1e-5));
}

TEST_CASE("reflection probes: probes blend the higher priority first, then the smaller box")
{
    rendering_engine::reflection_probe_proxy building{};
    building.half_extents = vec3{20.0f, 20.0f, 10.0f};
    rendering_engine::reflection_probe_proxy room{};
    room.half_extents = vec3{3.0f, 3.0f, 2.0f};
    rendering_engine::reflection_probe_proxy hero{};
    hero.half_extents = vec3{50.0f, 50.0f, 50.0f};
    hero.priority = 1;
    rendering_engine::reflection_probe_proxy off{};
    off.enabled = false;

    const std::vector<rendering_engine::reflection_probe_entry> entries{
        {&building, 0}, {&room, 1}, {&off, 2}, {&hero, 3}};
    std::vector<rendering_engine::gpu_reflection_probe> packed;
    rendering_engine::pack_reflection_probes(entries, packed);
    REQUIRE(packed.size() == 3);
    CHECK(packed[0].params.y == 3.0f);
    CHECK(packed[1].params.y == 1.0f);
    CHECK(packed[2].params.y == 0.0f);
    CHECK(packed[1].extents.x == 3.0f);
    CHECK(packed[1].bounds.w == doctest::Approx(core::math::length(room.half_extents)));
}

TEST_CASE("reflection probes: the schedule gives each probe a layer and captures it a face at a time")
{
    rendering_engine::reflection_probe_schedule schedule{2};
    CHECK_FALSE(schedule.next().has_value());

    const std::vector<rendering_engine::reflection_probe_state> three{
        {handle(0), 1, true}, {handle(1), 1, true}, {handle(2), 1, true}};
    schedule.update(three);
    // Two layers, three probes: the third waits.
    CHECK(schedule.layer_of(handle(0)) == 0u);
    CHECK(schedule.layer_of(handle(1)) == 1u);
    CHECK_FALSE(schedule.layer_of(handle(2)).has_value());

    CHECK(capture_one_probe(schedule) == handle(0));
    CHECK(schedule.ready(handle(0)));
    CHECK_FALSE(schedule.ready(handle(1)));
    CHECK(capture_one_probe(schedule) == handle(1));
    CHECK_FALSE(schedule.next().has_value());

    SUBCASE("a moved probe is captured again while it keeps its layer and its old capture")
    {
        const std::vector<rendering_engine::reflection_probe_state> moved{
            {handle(0), 2, true}, {handle(1), 1, true}, {handle(2), 1, true}};
        schedule.update(moved);
        CHECK(schedule.ready(handle(0)));
        CHECK(capture_one_probe(schedule) == handle(0));
        CHECK_FALSE(schedule.next().has_value());
    }

    SUBCASE("a probe that moves mid-capture starts over")
    {
        const std::vector<rendering_engine::reflection_probe_state> moved{
            {handle(0), 2, true}, {handle(1), 1, true}, {handle(2), 1, true}};
        schedule.update(moved);
        schedule.captured(*schedule.next());
        schedule.captured(*schedule.next());
        const std::vector<rendering_engine::reflection_probe_state> again{
            {handle(0), 3, true}, {handle(1), 1, true}, {handle(2), 1, true}};
        schedule.update(again);
        CHECK(schedule.next()->face == 0u);
        CHECK(capture_one_probe(schedule) == handle(0));
        CHECK_FALSE(schedule.next().has_value());
    }

    SUBCASE("a removed or disabled probe frees its layer for one that waits")
    {
        const std::vector<rendering_engine::reflection_probe_state> fewer{{handle(1), 1, false}, {handle(2), 1, true}};
        schedule.update(fewer);
        CHECK_FALSE(schedule.layer_of(handle(0)).has_value());
        CHECK_FALSE(schedule.layer_of(handle(1)).has_value());
        CHECK(schedule.layer_of(handle(2)) == 0u);
        CHECK_FALSE(schedule.ready(handle(2)));
        CHECK(capture_one_probe(schedule) == handle(2));
        CHECK(schedule.ready(handle(2)));
    }
}

TEST_CASE("reflection probes: the render world keeps probe proxies by handle")
{
    rendering_engine::render_world world;
    rendering_engine::reflection_probe_proxy proxy{};
    proxy.priority = 4;
    const rendering_engine::reflection_probe_proxy_handle probe = world.create_reflection_probe(proxy);
    REQUIRE(world.reflection_probe(probe) != nullptr);
    CHECK(world.reflection_probe(probe)->priority == 4);
    CHECK(world.reflection_probes().size() == 1);
    CHECK(world.reflection_probe_at(0) == probe);
    world.destroy_reflection_probe(probe);
    CHECK(world.reflection_probe(probe) == nullptr);
    CHECK(world.reflection_probes().empty());
}

TEST_CASE("reflection probes: a baked probe holds a layer, is never captured and is ready once uploaded")
{
    rendering_engine::reflection_probe_schedule schedule{2};
    const std::vector<rendering_engine::reflection_probe_state> baked{{handle(0), 1, true, true},
                                                                      {handle(1), 1, true, false}};
    schedule.update(baked);
    CHECK(schedule.layer_of(handle(0)) == 0u);
    CHECK_FALSE(schedule.ready(handle(0)));

    // Only the probe without a capture is captured.
    CHECK(capture_one_probe(schedule) == handle(1));
    CHECK_FALSE(schedule.next().has_value());
    schedule.baked_uploaded(handle(0));
    CHECK(schedule.ready(handle(0)));
    // A run-time probe is not made ready by an upload.
    schedule.baked_uploaded(handle(1));

    SUBCASE("a baked probe that moves keeps its capture")
    {
        const std::vector<rendering_engine::reflection_probe_state> moved{{handle(0), 2, true, true},
                                                                          {handle(1), 1, true, false}};
        schedule.update(moved);
        CHECK(schedule.ready(handle(0)));
        CHECK_FALSE(schedule.next().has_value());
    }

    SUBCASE("a probe that loses its capture is captured at run time")
    {
        const std::vector<rendering_engine::reflection_probe_state> unbaked{{handle(0), 1, true, false},
                                                                            {handle(1), 1, true, false}};
        schedule.update(unbaked);
        CHECK_FALSE(schedule.ready(handle(0)));
        CHECK(capture_one_probe(schedule) == handle(0));
        CHECK(schedule.ready(handle(0)));
    }

    SUBCASE("a probe that gains a capture mid-capture stops being captured")
    {
        const std::vector<rendering_engine::reflection_probe_state> moved{{handle(0), 1, true, true},
                                                                          {handle(1), 2, true, false}};
        schedule.update(moved);
        schedule.captured(*schedule.next());
        const std::vector<rendering_engine::reflection_probe_state> now_baked{{handle(0), 1, true, true},
                                                                              {handle(1), 2, true, true}};
        schedule.update(now_baked);
        CHECK_FALSE(schedule.next().has_value());
        CHECK_FALSE(schedule.ready(handle(1)));
        schedule.baked_uploaded(handle(1));
        CHECK(schedule.ready(handle(1)));
    }
}
