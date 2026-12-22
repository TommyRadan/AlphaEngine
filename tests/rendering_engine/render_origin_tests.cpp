// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>

#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/view_history.hpp>
#include <rendering_engine/render_origin.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>

// The render origin (rendering_engine/render_origin.hpp): where it moves as
// the camera does, what the render world does with its proxies when it
// moves, and how a view's history follows it.

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    bool near(const math::vec3& a, const math::vec3& b, float tolerance = 1e-4f)
    {
        return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
    }

    math::vec3 translation(const math::mat4& m)
    {
        return math::vec3{m.m[12], m.m[13], m.m[14]};
    }
} // namespace

TEST_CASE("render origin: stays at zero near the world's origin and follows a far camera on its grid")
{
    const math::dvec3 zero{};
    CHECK(re::next_render_origin(zero, math::dvec3{0.0, 0.0, 0.0}) == zero);
    CHECK(re::next_render_origin(zero, math::dvec3{2000.0, -2000.0, 500.0}) == zero);
    CHECK(re::next_render_origin(zero, math::dvec3{0.0, 0.0, 50000.0}) == zero);

    const math::dvec3 far = re::next_render_origin(zero, math::dvec3{100000.0, 100000.0, 30.0});
    CHECK(far == math::dvec3{100352.0, 100352.0, 0.0});
    // It stays while the camera is within reach of it, and moves once it strays.
    CHECK(re::next_render_origin(far, math::dvec3{101000.0, 99000.0, 0.0}) == far);
    CHECK(re::next_render_origin(far, math::dvec3{102500.0, 100352.0, 0.0}) == math::dvec3{102400.0, 100352.0, 0.0});
}

TEST_CASE("render origin: a move shifts every pose the world keeps and is handed to the renderer once")
{
    re::render_world world;
    const auto mesh = world.create_mesh(re::mesh_description{}, math::translate(math::vec3{3000.0f, 0.0f, 1.0f}));
    re::light_proxy light{};
    light.type = re::light_type::point;
    light.position = math::vec3{3005.0f, 0.0f, 2.0f};
    const auto lamp = world.create_light(light, true);
    re::camera_proxy camera{};
    camera.world = math::translate(math::vec3{3010.0f, 0.0f, 1.5f});
    const auto eye = world.create_camera(camera);

    // What the frame before drew the mesh with, which moves with it.
    world.mesh(mesh)->previous_world = math::translate(math::vec3{2999.0f, 0.0f, 1.0f});
    const uint64_t revision = world.origin_revision();
    CHECK_FALSE(world.update_render_origin(math::dvec3{1000.0, 0.0, 0.0}));
    REQUIRE(world.update_render_origin(math::dvec3{3010.0, 0.0, 1.5}));
    CHECK(world.render_origin() == math::dvec3{3072.0, 0.0, 0.0});
    CHECK(world.origin_revision() == revision + 1);

    CHECK(near(translation(world.mesh(mesh)->world), math::vec3{-72.0f, 0.0f, 1.0f}));
    CHECK(near(translation(world.mesh(mesh)->previous_world), math::vec3{-73.0f, 0.0f, 1.0f}));
    CHECK(near(world.light(lamp)->position, math::vec3{-67.0f, 0.0f, 2.0f}));
    CHECK(near(translation(world.camera(eye)->world), math::vec3{-62.0f, 0.0f, 1.5f}));

    CHECK(near(world.take_origin_shift(), math::vec3{3072.0f, 0.0f, 0.0f}));
    CHECK(world.take_origin_shift() == math::vec3{});
}

TEST_CASE("render origin: a view's previous view-projection follows the origin it was drawn with")
{
    re::view_history history;
    re::camera_proxy camera{};
    camera.view = math::look_at(math::vec3{0.0f, -5.0f, 1.0f}, math::vec3{0.0f, 0.0f, 1.0f}, math::world_up);
    camera.projection = math::perspective_reversed(1.0f, 1.5f, 0.1f, 100.0f);
    const re::camera_proxy_handle handle{0, 1};

    history.end(&camera, handle, math::vec2{}, math::dvec3{});
    const math::dvec3 moved{1024.0, 0.0, 0.0};
    const re::view_reprojection next = history.begin(&camera, handle, moved);
    REQUIRE(next.has_previous);

    // A point fixed in the world, at x = 1030: 6 m from the new origin, and
    // where the previous frame saw it, 1030 m from the old one.
    const math::vec4 now = next.previous_view_projection * math::vec4{6.0f, 0.0f, 1.0f, 1.0f};
    const math::vec4 then = camera.projection * camera.view * math::vec4{1030.0f, 0.0f, 1.0f, 1.0f};
    CHECK(std::abs(now.x / now.w - then.x / then.w) < 1e-4f);
    CHECK(std::abs(now.y / now.w - then.y / then.w) < 1e-4f);
}
