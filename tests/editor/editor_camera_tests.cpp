// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <core/math/math.hpp>
#include <core/math/quat.hpp>
#include <editor/editor_camera.hpp>

namespace
{
    constexpr float k_epsilon = 1.0e-4f;

    void check_near(const core::math::vec3& actual, const core::math::vec3& expected)
    {
        CHECK(actual.x == doctest::Approx(expected.x).epsilon(k_epsilon));
        CHECK(actual.y == doctest::Approx(expected.y).epsilon(k_epsilon));
        CHECK(actual.z == doctest::Approx(expected.z).epsilon(k_epsilon));
    }
} // namespace

TEST_CASE("editor camera: an unturned camera looks along world forward with world right on its right")
{
    const editor::fly_camera camera;
    check_near(camera.forward(), core::math::world_forward);
    check_near(camera.right(), core::math::world_right);
    check_near(camera.orientation() * core::math::world_forward, core::math::world_forward);
    check_near(camera.orientation() * core::math::world_up, core::math::world_up);
}

TEST_CASE("editor camera: moving forward, right and up follows the camera's frame over the frame's seconds")
{
    editor::fly_camera camera;
    camera.yaw = core::math::half_pi; // facing +Y
    camera.speed = 2.0f;

    editor::fly_input input;
    input.move = core::math::vec3{1.0f, 0.0f, 0.0f};
    input.seconds = 0.5f;
    camera.apply(input);
    check_near(camera.position, core::math::vec3{0.0f, 1.0f, 0.0f});

    input.move = core::math::vec3{0.0f, 1.0f, 1.0f};
    camera.apply(input);
    // Right of +Y is +X; up is world up whatever the yaw.
    check_near(camera.position, core::math::vec3{1.0f, 1.0f, 1.0f});

    input.move = core::math::vec3{-1.0f, 0.0f, 0.0f};
    input.fast = true;
    camera.apply(input);
    check_near(camera.position, core::math::vec3{1.0f, 1.0f - camera.fast_multiplier, 1.0f});
}

TEST_CASE("editor camera: mouse motion turns the view and the pitch stops short of straight up and down")
{
    editor::fly_camera camera;
    camera.look_sensitivity = 0.01f;

    editor::fly_input input;
    input.look = core::math::vec2{-100.0f, 0.0f}; // left: counter-clockwise from above
    camera.apply(input);
    CHECK(camera.yaw == doctest::Approx(1.0f));

    input.look = core::math::vec2{0.0f, -10000.0f}; // far up
    camera.apply(input);
    CHECK(camera.pitch == doctest::Approx(editor::fly_camera::max_pitch));
    CHECK(camera.forward().z < 1.0f);

    input.look = core::math::vec2{0.0f, 20000.0f}; // far down
    camera.apply(input);
    CHECK(camera.pitch == doctest::Approx(-editor::fly_camera::max_pitch));
}

TEST_CASE("editor camera: a camera taken from a world pose keeps its position and view direction")
{
    editor::fly_camera source;
    source.position = core::math::vec3{3.0f, -2.0f, 5.0f};
    source.yaw = 2.0f;
    source.pitch = -0.5f;

    const core::math::mat4 world =
        core::math::translate(core::math::mat4{1.0f}, source.position) * core::math::to_mat4(source.orientation());
    const editor::fly_camera taken = editor::fly_camera::from_world(world);
    check_near(taken.position, source.position);
    CHECK(taken.yaw == doctest::Approx(source.yaw));
    CHECK(taken.pitch == doctest::Approx(source.pitch));
}
