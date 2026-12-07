// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <tests/runtime/physics_fixture.hpp>

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    // 33 × 33 samples of rolling hills, a sample every 2 m over 64 m.
    assets::heightmap hills()
    {
        assets::heightmap heights;
        heights.resolution = 33;
        heights.samples.resize(33u * 33u);
        for (uint32_t row = 0; row < 33; ++row)
        {
            for (uint32_t column = 0; column < 33; ++column)
            {
                const double wave = std::sin(column * 0.35) * std::cos(row * 0.27);
                heights.samples[row * 33u + column] = static_cast<uint16_t>(32768.0 + 20000.0 * wave);
            }
        }
        return heights;
    }

    // One texel per cell; the 4 × 4 cells from column 20, row 10 are a hole,
    // which spans x from +8 to +16 m and y from +12 to +4 m.
    assets::image holed()
    {
        assets::image splat{32, 32, assets::color{255, 0, 0, 0}};
        for (uint32_t y = 10; y < 14; ++y)
        {
            for (uint32_t x = 20; x < 24; ++x)
            {
                splat.set_pixel(x, y, assets::color{0, 0, 0, 0});
            }
        }
        return splat;
    }

    // A terrain on a node at (10, -5, 2) with a heightfield collider, stepped into the world.
    struct terrain_fixture : tests::physics_fixture
    {
        terrain_fixture() : ground{scene.create_node()}
        {
            ground.transform.set_position(origin);
            runtime::terrain_component made;
            made.size = 64.0f;
            made.height_scale = 16.0f;
            made.set_heightmap(hills());
            made.set_splat_map(holed());
            terrain = ground.add_component(std::move(made));
            physics::collider_state& shape = colliders.emplace_back();
            shape.settings.shape = physics::collider_shape::heightfield;
            world.attach(ground, shape);
            step(step_seconds);
        }

        // Where a ray straight down at the world point (x, y) hits, if it hits the terrain.
        std::optional<float> ground_at(float x, float y) const
        {
            const std::optional<physics::raycast_hit> hit =
                world.raycast(math::ray{math::vec3{x, y, 100.0f}, math::vec3{0.0f, 0.0f, -1.0f}}, 200.0f);
            if (!hit.has_value() || hit->node != &ground)
            {
                return std::nullopt;
            }
            return hit->point.z;
        }

        static constexpr math::vec3 origin{10.0f, -5.0f, 2.0f};
        runtime::node& ground;
        runtime::terrain_component* terrain{nullptr};
    };

    // The collider stores its heights compressed; this is the most it may stray.
    constexpr float tolerance = 0.05f;
} // namespace

TEST_CASE("terrain collision: a ray down hits the heightfield where the terrain's surface is, and not in its hole")
{
    terrain_fixture fixture;
    REQUIRE(fixture.terrain != nullptr);
    // A grid of rays from -30 m to +30 m on each axis, at steps that do not fall on the samples.
    for (int column = 0; column < 9; ++column)
    {
        const float x = -30.0f + 7.3f * static_cast<float>(column);
        for (int row = 0; row < 10; ++row)
        {
            const float y = -30.0f + 6.1f * static_cast<float>(row);
            const float wx = terrain_fixture::origin.x + x;
            const float wy = terrain_fixture::origin.y + y;
            const std::optional<float> expected = fixture.terrain->height_at(fixture.ground, wx, wy);
            const std::optional<float> hit = fixture.ground_at(wx, wy);
            INFO("at " << x << ", " << y);
            REQUIRE(expected.has_value() == hit.has_value());
            if (hit.has_value())
            {
                CHECK(std::fabs(*hit - *expected) <= tolerance);
            }
        }
    }

    // The hole's middle lets a ray through; its edge and the ground beside it do not.
    CHECK_FALSE(fixture.ground_at(terrain_fixture::origin.x + 12.0f, terrain_fixture::origin.y + 8.0f).has_value());
    CHECK(fixture.ground_at(terrain_fixture::origin.x + 19.0f, terrain_fixture::origin.y + 8.0f).has_value());
    CHECK(fixture.ground_at(terrain_fixture::origin.x + 12.0f, terrain_fixture::origin.y + 15.0f).has_value());
}

TEST_CASE("terrain collision: a body dropped on the terrain comes to rest on it, and one over the hole falls through")
{
    terrain_fixture fixture;
    // The bottom of the hills' lowest hollow, where a unit cube sits level.
    const float wx = terrain_fixture::origin.x - 23.0f;
    const float wy = terrain_fixture::origin.y + 8.7f;
    const float surface = *fixture.terrain->height_at(fixture.ground, wx, wy);
    physics::rigidbody_state& resting = fixture.add_cube(math::vec3{wx, wy, surface + 3.0f});
    physics::rigidbody_state& falling = fixture.add_cube(math::vec3{
        terrain_fixture::origin.x + 12.0f, terrain_fixture::origin.y + 8.0f, terrain_fixture::origin.z + 20.0f});
    fixture.step(3.0);
    const math::vec3 rest = tests::physics_fixture::position(resting);
    CHECK(rest.x == doctest::Approx(wx).epsilon(0.01));
    CHECK(std::fabs(rest.z - (surface + 0.5f)) <= tolerance + 0.03f);
    CHECK(tests::physics_fixture::position(falling).z < terrain_fixture::origin.z - 10.0f);
}

TEST_CASE("terrain collision: a brush changes the collider where it reaches at the next step")
{
    terrain_fixture fixture;
    const math::vec3 centre{terrain_fixture::origin.x - 14.0f, terrain_fixture::origin.y - 14.0f, 0.0f};
    const float before = *fixture.ground_at(centre.x, centre.y);
    const float far_before = *fixture.ground_at(centre.x + 20.0f, centre.y);

    assets::terrain_brush raise_brush{};
    raise_brush.mode = assets::terrain_brush_mode::raise;
    raise_brush.radius = 6.0f;
    raise_brush.strength = 3.0f;
    const assets::terrain_edit edit = fixture.terrain->apply_brush(fixture.ground, centre, raise_brush);
    REQUIRE_FALSE(edit.samples.empty());
    fixture.step(tests::physics_fixture::step_seconds);
    const float after = *fixture.ground_at(centre.x, centre.y);
    CHECK(after == doctest::Approx(before + 3.0f).epsilon(0.02));
    CHECK(after == doctest::Approx(*fixture.terrain->height_at(fixture.ground, centre.x, centre.y)).epsilon(0.01));
    CHECK(*fixture.ground_at(centre.x + 20.0f, centre.y) == doctest::Approx(far_before).epsilon(0.01));

    // A hole cut by a brush lets rays through at the next step, and paint fills it again.
    assets::terrain_brush cut{};
    cut.mode = assets::terrain_brush_mode::hole;
    cut.radius = 5.0f;
    fixture.terrain->apply_brush(fixture.ground, centre, cut);
    fixture.step(tests::physics_fixture::step_seconds);
    CHECK_FALSE(fixture.ground_at(centre.x, centre.y).has_value());
    assets::terrain_brush fill{};
    fill.mode = assets::terrain_brush_mode::paint;
    fill.radius = 6.0f;
    fill.strength = 1.0f;
    fill.falloff = 0.0f;
    fixture.terrain->apply_brush(fixture.ground, centre, fill);
    fixture.step(tests::physics_fixture::step_seconds);
    CHECK(fixture.ground_at(centre.x, centre.y).has_value());

    // A new heightmap builds the collider again.
    assets::heightmap flat;
    flat.resolution = 9;
    flat.samples.assign(81, 0);
    fixture.terrain->set_heightmap(flat);
    fixture.step(tests::physics_fixture::step_seconds);
    CHECK(*fixture.ground_at(centre.x, centre.y) == doctest::Approx(terrain_fixture::origin.z).epsilon(0.001));
}
