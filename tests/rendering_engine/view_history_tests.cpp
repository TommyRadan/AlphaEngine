// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/passes/view_history.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    re::camera_proxy camera_at(float x)
    {
        re::camera_proxy camera{};
        const math::vec3 eye{x, 0.0f, 0.0f};
        camera.view = math::look_at(eye, eye + math::vec3{0.0f, 0.0f, -1.0f}, math::vec3{0.0f, 1.0f, 0.0f});
        camera.projection = math::perspective_reversed(1.0f, 1.5f, 0.1f, 100.0f);
        return camera;
    }

    constexpr re::camera_proxy_handle first_camera{0, 1};
    constexpr re::camera_proxy_handle second_camera{1, 1};
} // namespace

TEST_CASE("view history: a frame reprojects against the previous frame of the same camera")
{
    re::view_history history;
    re::camera_proxy camera = camera_at(0.0f);

    // Nothing before the first frame.
    const re::view_reprojection first = history.begin(&camera, first_camera);
    CHECK_FALSE(first.has_previous);
    CHECK_FALSE(first.cut);
    history.end(&camera, first_camera, math::vec2{0.25f, -0.5f});

    const math::mat4 drawn = camera.projection * camera.view;
    camera = camera_at(1.0f);
    const re::view_reprojection second = history.begin(&camera, first_camera);
    CHECK(second.has_previous);
    CHECK_FALSE(second.cut);
    CHECK(second.previous_view_projection == drawn);
    CHECK(second.previous_jitter.x == 0.25f);
    CHECK(second.previous_jitter.y == -0.5f);
}

TEST_CASE("view history: another camera, or a frame without one, leaves nothing to reproject against")
{
    re::view_history history;
    const re::camera_proxy camera = camera_at(0.0f);
    history.end(&camera, first_camera, math::vec2{});

    CHECK_FALSE(history.begin(&camera, second_camera).has_previous);

    history.end(nullptr, re::camera_proxy_handle{}, math::vec2{});
    CHECK_FALSE(history.begin(&camera, first_camera).has_previous);
}

TEST_CASE("view history: a camera cut drops the previous frame for one frame")
{
    re::view_history history;
    re::camera_proxy camera = camera_at(0.0f);
    history.end(&camera, first_camera, math::vec2{});

    camera.cut_revision = 1;
    const re::view_reprojection cut = history.begin(&camera, first_camera);
    CHECK(cut.cut);
    CHECK_FALSE(cut.has_previous);
    history.end(&camera, first_camera, math::vec2{});

    // The frame after the cut reprojects again.
    const re::view_reprojection after = history.begin(&camera, first_camera);
    CHECK_FALSE(after.cut);
    CHECK(after.has_previous);

    // A cut on a camera that just took over is no cut of this view: it
    // starts fresh anyway.
    camera.cut_revision = 2;
    const re::view_reprojection switched = history.begin(&camera, second_camera);
    CHECK_FALSE(switched.cut);
    CHECK_FALSE(switched.has_previous);
}
