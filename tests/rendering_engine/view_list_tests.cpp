// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <vector>

#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/view.hpp>

namespace
{
    namespace re = rendering_engine;

    constexpr uint32_t drawable_width = 640;
    constexpr uint32_t drawable_height = 360;

    re::camera_proxy camera_with_priority(int priority)
    {
        re::camera_proxy camera{};
        camera.priority = priority;
        return camera;
    }

    re::camera_proxy texture_camera(uint64_t target, uint32_t width, uint32_t height, int priority = 0)
    {
        re::camera_proxy camera = camera_with_priority(priority);
        camera.target = re::gpu::render_target{target};
        camera.target_width = width;
        camera.target_height = height;
        return camera;
    }

    re::camera_proxy viewport_camera(const re::camera_viewport& viewport, int priority = 0)
    {
        re::camera_proxy camera = camera_with_priority(priority);
        camera.viewport = viewport;
        return camera;
    }

    std::vector<re::view> views_of(const re::render_world& world, float render_scale = 1.0f)
    {
        std::vector<re::view> views;
        re::collect_views(world, drawable_width, drawable_height, render_scale, views);
        return views;
    }
} // namespace

TEST_CASE("view list: a world without cameras renders one main view with no camera")
{
    re::render_world world;
    const std::vector<re::view> views = views_of(world, 0.5f);
    REQUIRE(views.size() == 1);
    CHECK(views[0].key.main());
    CHECK_FALSE(views[0].camera.valid());
    CHECK(views[0].proxy == nullptr);
    CHECK(views[0].on_swapchain());
    CHECK(views[0].viewport == re::view_rect{0, 0, drawable_width, drawable_height});
    CHECK(views[0].render_scale == 0.5f);
}

TEST_CASE("view list: the main view renders the arbitration's camera")
{
    re::render_world world;
    world.create_camera(camera_with_priority(0));
    const re::camera_proxy_handle winner = world.create_camera(camera_with_priority(5));
    world.create_camera(camera_with_priority(1));

    const std::vector<re::view> views = views_of(world);
    REQUIRE(views.size() == 1);
    CHECK(views[0].key.main());
    CHECK(views[0].camera == winner);
    CHECK(views[0].proxy == world.camera(winner));
}

TEST_CASE("view list: a camera with a render target renders its own view first, at the target's size")
{
    re::render_world world;
    const re::camera_proxy_handle player = world.create_camera(camera_with_priority(0));
    // A higher priority than the player's: a target camera never takes the main view.
    const re::camera_proxy_handle monitor = world.create_camera(texture_camera(42, 256, 128, 10));

    CHECK(world.active_camera() == player);
    const std::vector<re::view> views = views_of(world, 0.5f);
    REQUIRE(views.size() == 2);
    CHECK(views[0].camera == monitor);
    CHECK(views[0].key == re::view_key{monitor});
    CHECK_FALSE(views[0].on_swapchain());
    CHECK(views[0].output == re::gpu::render_target{42});
    CHECK(views[0].viewport == re::view_rect{0, 0, 256, 128});
    CHECK(views[0].render_scale == 0.5f);
    CHECK(views[1].key.main());
    CHECK(views[1].camera == player);
}

TEST_CASE("view list: split screen renders a view per rectangle and no main view")
{
    re::render_world world;
    const re::camera_proxy_handle left = world.create_camera(viewport_camera({0.0f, 0.0f, 0.5f, 1.0f}));
    const re::camera_proxy_handle right = world.create_camera(viewport_camera({0.5f, 0.0f, 0.5f, 1.0f}));

    CHECK_FALSE(world.active_camera().valid());
    const std::vector<re::view> views = views_of(world);
    REQUIRE(views.size() == 2);
    CHECK(views[0].camera == left);
    CHECK(views[0].on_swapchain());
    CHECK(views[0].viewport == re::view_rect{0, 0, 320, 360});
    CHECK(views[1].camera == right);
    CHECK(views[1].viewport == re::view_rect{320, 0, 320, 360});
}

TEST_CASE("view list: rectangles draw over the main view by ascending priority")
{
    re::render_world world;
    const re::camera_proxy_handle inset_high = world.create_camera(viewport_camera({0.7f, 0.7f, 0.3f, 0.3f}, 2));
    const re::camera_proxy_handle player = world.create_camera(camera_with_priority(0));
    const re::camera_proxy_handle inset_low = world.create_camera(viewport_camera({0.0f, 0.7f, 0.3f, 0.3f}, 1));

    const std::vector<re::view> views = views_of(world);
    REQUIRE(views.size() == 3);
    CHECK(views[0].camera == player);
    CHECK(views[1].camera == inset_low);
    CHECK(views[2].camera == inset_high);
}

TEST_CASE("view list: render targets render by ascending priority, and a camera's own scale wins")
{
    re::render_world world;
    re::camera_proxy scaled = texture_camera(7, 64, 64, 3);
    scaled.render_scale = 0.25f;
    const re::camera_proxy_handle second = world.create_camera(scaled);
    const re::camera_proxy_handle first = world.create_camera(texture_camera(8, 64, 64, -1));
    re::camera_proxy disabled = texture_camera(9, 64, 64, 0);
    disabled.enabled = false;
    world.create_camera(disabled);

    const std::vector<re::view> views = views_of(world);
    REQUIRE(views.size() == 3);
    CHECK(views[0].camera == first);
    CHECK(views[1].camera == second);
    CHECK(views[1].render_scale == 0.25f);
    CHECK(views[2].key.main());
    CHECK_FALSE(views[2].camera.valid());
}

TEST_CASE("view list: a viewport rounds to whole pixels inside its target")
{
    CHECK(re::viewport_pixels({}, 640, 360) == re::view_rect{0, 0, 640, 360});
    CHECK(re::viewport_pixels({0.25f, 0.5f, 0.5f, 0.5f}, 640, 360) == re::view_rect{160, 180, 320, 180});
    // Past the edge: clamped to the target.
    CHECK(re::viewport_pixels({0.75f, 0.0f, 0.5f, 2.0f}, 640, 360) == re::view_rect{480, 0, 160, 360});
    // Empty: still a pixel, inside the target.
    CHECK(re::viewport_pixels({1.0f, 1.0f, 0.0f, 0.0f}, 640, 360) == re::view_rect{639, 359, 1, 1});
    // A degenerate target: a pixel.
    CHECK(re::viewport_pixels({}, 0, 0) == re::view_rect{0, 0, 1, 1});
}
