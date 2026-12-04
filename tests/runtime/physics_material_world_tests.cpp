// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>

#include <assets/physics_material.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/physics_material.hpp>
#include <tests/runtime/physics_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;
    using assets::physics_combine;

    std::shared_ptr<const physics::physics_material> ice()
    {
        assets::physics_material settings;
        settings.friction = 0.02f;
        settings.friction_combine = physics_combine::minimum;
        return physics::make_material(settings);
    }

    std::shared_ptr<const physics::physics_material> rubber()
    {
        assets::physics_material settings;
        settings.friction = 1.0f;
        settings.restitution = 0.9f;
        settings.restitution_combine = physics_combine::maximum;
        return physics::make_material(settings);
    }

    // How far a cube pushed along +x at 5 m/s slides over a floor of @p floor_material in two seconds.
    float slide_distance(const std::shared_ptr<const physics::physics_material>& floor_material)
    {
        tests::physics_fixture fixture;
        fixture.add_floor().settings.material = floor_material;
        physics::rigidbody_state& cube = fixture.add_cube(math::vec3{0.0f, 0.0f, 0.5f});
        fixture.step(0.25);
        const float start = tests::physics_fixture::position(cube).x;
        cube.linear_velocity = math::vec3{5.0f, 0.0f, 0.0f};
        cube.velocity_dirty = true;
        fixture.step(2.0);
        return tests::physics_fixture::position(cube).x - start;
    }

    // The highest a ball dropped from 3 m onto a floor of @p floor_material rises again after it first lands.
    float bounce_height(const std::shared_ptr<const physics::physics_material>& floor_material)
    {
        tests::physics_fixture fixture;
        fixture.add_floor().settings.material = floor_material;
        physics::collider_settings ball;
        ball.shape = physics::collider_shape::sphere;
        ball.radius = 0.5f;
        physics::rigidbody_state& body = fixture.add_body(math::vec3{0.0f, 0.0f, 3.0f}, ball, 1.0f);
        bool landed = false;
        float highest = 0.0f;
        for (int step = 0; step < 160; ++step)
        {
            fixture.step(tests::physics_fixture::step_seconds);
            const float height = tests::physics_fixture::position(body).z;
            landed = landed || height < 0.6f;
            if (landed)
            {
                highest = std::max(highest, height);
            }
        }
        REQUIRE(landed);
        return highest;
    }
} // namespace

TEST_CASE("physics material: a cube slides far over ice and soon stops on rubber")
{
    const float on_ice = slide_distance(ice());
    const float on_rubber = slide_distance(rubber());
    const float on_plain = slide_distance(nullptr);
    // Ice's minimum beats the cube's geometric mean: 0.02, a deceleration of about 0.2 m/s^2.
    CHECK(on_ice > 9.0f);
    // Rubber against the cube's 0.5: sqrt(0.5) ~ 0.71, which stops it within a metre and a half.
    CHECK(on_rubber < 2.0f);
    CHECK(on_rubber < on_plain);
    CHECK(on_plain < on_ice);
}

TEST_CASE("physics material: a ball bounces off rubber and not off a floor with no material")
{
    CHECK(bounce_height(rubber()) > 1.5f);
    CHECK(bounce_height(nullptr) < 0.7f);

    // The same bouncy floor combining by its minimum takes the ball's own restitution of 0: a body with no
    // material meets a material by the material's modes.
    assets::physics_material dull = rubber()->settings;
    dull.restitution_combine = physics_combine::minimum;
    CHECK(bounce_height(physics::make_material(dull)) < 0.7f);
}

TEST_CASE("physics material: a material given or taken away between steps applies at the next step")
{
    tests::physics_fixture fixture;
    physics::collider_state& floor = fixture.add_floor();
    floor.settings.material = ice();
    physics::rigidbody_state& cube = fixture.add_cube(math::vec3{0.0f, 0.0f, 0.5f});
    fixture.step(0.25);
    cube.linear_velocity = math::vec3{5.0f, 0.0f, 0.0f};
    cube.velocity_dirty = true;
    fixture.step(0.5);
    CHECK(cube.linear_velocity.x > 4.5f);

    floor.settings.material = rubber();
    fixture.step(1.0);
    CHECK(cube.linear_velocity.x == doctest::Approx(0.0f).epsilon(0.05));
}

TEST_CASE("physics material: a material file loads once while held, and a file that is no material does not load")
{
    tests::temporary_directory content;
    const auto ice_file =
        content.write_file("ice.physmat.json", R"({"friction": 0.02, "friction_combine": "minimum"})");
    const auto broken_file = content.write_file("broken.physmat.json", R"({"friction": "slippery"})");

    std::shared_ptr<const physics::physics_material> first = physics::load_material(ice_file);
    REQUIRE(first != nullptr);
    CHECK(first->settings.friction == doctest::Approx(0.02f));
    CHECK(first->settings.friction_combine == physics_combine::minimum);
    CHECK_FALSE(first->key.empty());
    CHECK(physics::load_material(ice_file) == first);

    first.reset();
    const std::shared_ptr<const physics::physics_material> again = physics::load_material(ice_file);
    REQUIRE(again != nullptr);
    CHECK(again->settings.friction == doctest::Approx(0.02f));

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(physics::load_material(broken_file) == nullptr);
    CHECK(physics::load_material(content.path() / "missing.physmat.json") == nullptr);
    CHECK(physics::make_material({})->key.empty());
}
