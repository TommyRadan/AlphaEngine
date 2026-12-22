// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/light.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/lighting/tube_light.hpp>

using rendering_engine::light_proxy;
using rendering_engine::light_type;
using rendering_engine::view_lights;
namespace math = core::math;

namespace
{
    // A camera at the origin looking down +X (the engine's forward), with
    // +Z up, a 90-degree vertical field of view and a far plane at 100.
    math::frustum forward_frustum()
    {
        const math::mat4 view =
            math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f});
        const math::mat4 projection = math::perspective_reversed(math::half_pi, 1.0f, 0.1f, 100.0f);
        return math::frustum::from_view_projection(projection * view);
    }

    // The lights a test enables, kept at stable addresses.
    struct light_set
    {
        std::deque<light_proxy> storage;
        std::vector<const light_proxy*> enabled;

        light_proxy& add(light_type type, math::vec3 position, float range, float intensity = 1.0f)
        {
            light_proxy& light = storage.emplace_back();
            light.type = type;
            light.position = position;
            light.range = range;
            light.intensity = intensity;
            enabled.push_back(&light);
            return light;
        }
    };
} // namespace

TEST_CASE("light selection: a local light whose reach lies outside the frustum is culled")
{
    light_set lights;
    const light_proxy& ahead = lights.add(light_type::point, math::vec3{10.0f, 0.0f, 0.0f}, 2.0f);
    lights.add(light_type::point, math::vec3{-10.0f, 0.0f, 0.0f}, 2.0f);
    // Behind the camera, but its range reaches into the view.
    const light_proxy& reaching = lights.add(light_type::point, math::vec3{-1.0f, 0.0f, 0.0f}, 2.0f);
    // No range: unbounded, never culled.
    const light_proxy& unbounded = lights.add(light_type::point, math::vec3{-50.0f, 0.0f, 0.0f}, 0.0f);

    const math::frustum frustum = forward_frustum();
    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, &frustum, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);

    REQUIRE(selected.point.size() == 3);
    CHECK(selected.point[0] == &ahead);
    CHECK(selected.point[1] == &reaching);
    CHECK(selected.point[2] == &unbounded);
    CHECK(selected.local_enabled == 4);
    CHECK(selected.local_culled == 1);
    CHECK(selected.local_dropped == 0);
}

TEST_CASE("light selection: a spot light is culled by its cone, not its whole range")
{
    light_set lights;
    // In front of the camera's near plane but pointing away from the view.
    light_proxy& away = lights.add(light_type::spot, math::vec3{-1.0f, 0.0f, 0.0f}, 5.0f);
    away.direction = math::vec3{-1.0f, 0.0f, 0.0f};
    away.outer_angle = 0.3f;
    // Same place, pointing into the view.
    light_proxy& into = lights.add(light_type::spot, math::vec3{-1.0f, 0.0f, 0.0f}, 5.0f);
    into.direction = math::vec3{1.0f, 0.0f, 0.0f};
    into.outer_angle = 0.3f;

    const math::frustum frustum = forward_frustum();
    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, &frustum, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);

    REQUIRE(selected.spot.size() == 1);
    CHECK(selected.spot[0] == &into);
    CHECK(selected.local_culled == 1);
}

TEST_CASE("light selection: a spot light's bounds hold its apex, its rim and its tip")
{
    for (const float angle : {0.2f, 0.7f, 1.2f})
    {
        light_proxy spot{};
        spot.type = light_type::spot;
        spot.position = math::vec3{1.0f, 2.0f, 3.0f};
        spot.direction = math::vec3{0.0f, 0.0f, -2.0f};
        spot.range = 4.0f;
        spot.outer_angle = angle;
        math::sphere bounds{};
        REQUIRE(rendering_engine::local_light_bounds(spot, bounds));
        const float slack = 1e-4f;
        const math::vec3 axis{0.0f, 0.0f, -1.0f};
        const math::vec3 side{std::sin(angle), 0.0f, -std::cos(angle)};
        CHECK(math::distance(bounds.center, spot.position) <= bounds.radius + slack);
        CHECK(math::distance(bounds.center, spot.position + axis * 4.0f) <= bounds.radius + slack);
        CHECK(math::distance(bounds.center, spot.position + side * 4.0f) <= bounds.radius + slack);
        // Never looser than the range sphere.
        CHECK(bounds.radius <= 4.0f + slack);
    }
}

TEST_CASE("light selection: under budget the kept lights stay in enable order wherever the camera is")
{
    light_set lights;
    for (int i = 0; i < 8; ++i)
    {
        lights.add(i % 2 == 0 ? light_type::point : light_type::spot,
                   math::vec3{5.0f + static_cast<float>(i), 0.0f, 0.0f},
                   3.0f,
                   static_cast<float>(8 - i));
    }

    view_lights near_view;
    view_lights far_view;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 8, near_view);
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{40.0f, 3.0f, 0.0f}, 8, far_view);

    CHECK(near_view.point == far_view.point);
    CHECK(near_view.spot == far_view.spot);
    REQUIRE(near_view.point.size() == 4);
    for (size_t i = 0; i < near_view.point.size(); ++i)
    {
        CHECK(near_view.point[i] == lights.enabled[i * 2]);
        CHECK(near_view.spot[i] == lights.enabled[i * 2 + 1]);
    }
}

TEST_CASE("light selection: over budget the least relevant lights are dropped")
{
    light_set lights;
    // Equal lights at growing distance from the eye, enabled far to near.
    for (int i = 0; i < 6; ++i)
    {
        lights.add(light_type::point, math::vec3{static_cast<float>(60 - i * 10), 0.0f, 0.0f}, 5.0f);
    }
    // A dim light right at the eye.
    lights.add(light_type::point, math::vec3{1.0f, 0.0f, 0.0f}, 5.0f, 0.01f);
    // A bright, wide light far away.
    lights.add(light_type::point, math::vec3{80.0f, 0.0f, 0.0f}, 80.0f, 4.0f);

    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 3, selected);

    CHECK(selected.local_dropped == 5);
    // The three most relevant, back in enable order: the two nearest of
    // the equal lights and the bright, wide one.
    REQUIRE(selected.point.size() == 3);
    CHECK(selected.point[0] == lights.enabled[4]);
    CHECK(selected.point[1] == lights.enabled[5]);
    CHECK(selected.point[2] == lights.enabled[7]);
}

TEST_CASE("light selection: shadow casters are ordered by relevance with their packed index")
{
    light_set lights;
    light_proxy& far_caster = lights.add(light_type::point, math::vec3{50.0f, 0.0f, 0.0f}, 5.0f);
    far_caster.cast_shadow = true;
    lights.add(light_type::point, math::vec3{3.0f, 0.0f, 0.0f}, 5.0f);
    light_proxy& near_caster = lights.add(light_type::point, math::vec3{4.0f, 0.0f, 0.0f}, 5.0f);
    near_caster.cast_shadow = true;
    light_proxy& spot_caster = lights.add(light_type::spot, math::vec3{2.0f, 0.0f, 0.0f}, 5.0f);
    spot_caster.cast_shadow = true;

    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);

    REQUIRE(selected.shadow_casters.size() == 3);
    const rendering_engine::local_shadow_caster* point = selected.first_shadow_caster(light_type::point);
    REQUIRE(point != nullptr);
    CHECK(point->light == &near_caster);
    CHECK(point->index == 2);
    const rendering_engine::local_shadow_caster* spot = selected.first_shadow_caster(light_type::spot);
    REQUIRE(spot != nullptr);
    CHECK(spot->light == &spot_caster);
    CHECK(spot->index == 0);
    CHECK(selected.shadow_casters.back().light == &far_caster);
}

TEST_CASE("light selection: equally relevant shadow casters keep their enable order")
{
    light_set lights;
    light_proxy& first = lights.add(light_type::point, math::vec3{5.0f, 0.0f, 0.0f}, 5.0f);
    first.cast_shadow = true;
    light_proxy& second = lights.add(light_type::point, math::vec3{-5.0f, 0.0f, 0.0f}, 5.0f);
    second.cast_shadow = true;

    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);

    REQUIRE(selected.shadow_casters.size() == 2);
    CHECK(selected.shadow_casters[0].light == &first);
    CHECK(selected.shadow_casters[1].light == &second);
}

TEST_CASE("light selection: shadow casters carry the key of their light")
{
    light_set lights;
    light_proxy& first = lights.add(light_type::spot, math::vec3{5.0f, 0.0f, 0.0f}, 5.0f);
    first.cast_shadow = true;
    lights.add(light_type::point, math::vec3{3.0f, 0.0f, 0.0f}, 5.0f);
    light_proxy& third = lights.add(light_type::point, math::vec3{2.0f, 0.0f, 0.0f}, 5.0f);
    third.cast_shadow = true;

    const std::vector<uint64_t> keys{70, 71, 72};
    view_lights keyed;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, keyed, keys);
    REQUIRE(keyed.shadow_casters.size() == 2);
    CHECK(keyed.shadow_casters[0].light == &third);
    CHECK(keyed.shadow_casters[0].key == 72);
    CHECK(keyed.shadow_casters[1].key == 70);

    // Without keys a light is keyed by its one-based place among the lights.
    view_lights unkeyed;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, unkeyed);
    REQUIRE(unkeyed.shadow_casters.size() == 2);
    CHECK(unkeyed.shadow_casters[0].key == 3);
    CHECK(unkeyed.shadow_casters[1].key == 1);
}

TEST_CASE("light selection: directional lights are kept to their capacity, the first caster marked")
{
    light_set lights;
    for (int i = 0; i < 6; ++i)
    {
        light_proxy& sun = lights.add(light_type::directional, math::vec3{0.0f, 0.0f, 0.0f}, 0.0f);
        sun.cast_shadow = i >= 2;
    }
    light_proxy& ambient = lights.add(light_type::ambient, math::vec3{0.0f, 0.0f, 0.0f}, 0.0f, 0.5f);
    ambient.color = math::vec3{0.2f, 0.4f, 0.6f};

    const math::frustum frustum = forward_frustum();
    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, &frustum, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);

    CHECK(selected.directional.size() == rendering_engine::max_directional_lights);
    CHECK(selected.directional_shadow_caster == 2);
    CHECK(selected.ambient.x == doctest::Approx(0.1f));
    CHECK(selected.ambient.z == doctest::Approx(0.3f));
}

TEST_CASE("light selection: the packed lights put the points first, then the spots")
{
    light_set lights;
    lights.add(light_type::spot, math::vec3{1.0f, 0.0f, 0.0f}, 4.0f, 2.0f);
    lights.add(light_type::point, math::vec3{2.0f, 0.0f, 0.0f}, 3.0f, 1.0f);
    lights.add(light_type::directional, math::vec3{0.0f, 0.0f, 0.0f}, 0.0f, 0.5f);

    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    rendering_engine::gpu_lights block{};
    std::vector<rendering_engine::gpu_local_light> local;
    rendering_engine::pack_lights(selected, block, local);

    CHECK(block.directional_count == 1);
    CHECK(block.point_count == 1);
    CHECK(block.spot_count == 1);
    REQUIRE(local.size() == 2);
    CHECK(local[0].position[0] == 2.0f);
    CHECK(local[0].attenuation[0] == 3.0f);
    CHECK(local[1].position[0] == 1.0f);
    CHECK(local[1].color[0] == 2.0f);
    CHECK(local[1].cone[0] < local[1].cone[1]);
    CHECK(local[0].position[3] == -1.0f);
    CHECK(local[1].position[3] == -1.0f);

    // The spot light's shadow tile reaches its entry, after the point light.
    const std::array<rendering_engine::local_shadow_light, 2> shadows{{{1, 3}, {9, 4}}};
    rendering_engine::set_shadow_tiles(shadows, local);
    CHECK(local[0].position[3] == -1.0f);
    CHECK(local[1].position[3] == 3.0f);
}

TEST_CASE("light selection: the area lights follow the spots, each packed with its shape")
{
    light_set lights;
    light_proxy& tube = lights.add(light_type::tube, math::vec3{3.0f, 0.0f, 0.0f}, 6.0f);
    tube.tangent = math::vec3{0.0f, 1.0f, 0.0f};
    tube.direction = math::vec3{1.0f, 0.0f, 0.0f};
    tube.length = 2.0f;
    tube.radius = 0.1f;
    light_proxy& disc = lights.add(light_type::disc, math::vec3{4.0f, 0.0f, 0.0f}, 6.0f);
    disc.direction = math::vec3{-1.0f, 0.0f, 0.0f};
    disc.tangent = math::vec3{0.0f, 1.0f, 0.0f};
    disc.radius = 0.5f;
    disc.two_sided = true;
    light_proxy& rect = lights.add(light_type::rect, math::vec3{5.0f, 0.0f, 0.0f}, 6.0f);
    rect.direction = math::vec3{-1.0f, 0.0f, 0.0f};
    rect.tangent = math::vec3{0.0f, 1.0f, 0.0f};
    rect.width = 2.0f;
    rect.height = 1.0f;
    lights.add(light_type::spot, math::vec3{1.0f, 0.0f, 0.0f}, 4.0f);

    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    REQUIRE(selected.area.size() == 3);
    CHECK(selected.area[0] == &tube);
    CHECK(selected.area[1] == &disc);
    CHECK(selected.area[2] == &rect);

    rendering_engine::gpu_lights block{};
    std::vector<rendering_engine::gpu_local_light> local;
    rendering_engine::pack_lights(selected, block, local);
    CHECK(block.spot_count == 1);
    CHECK(block.area_count == 3);
    REQUIRE(local.size() == 4);

    // The tube: its half axis along its tangent, its radius in cone x.
    const rendering_engine::gpu_local_light& packed_tube = local[1];
    CHECK(packed_tube.cone[3] == rendering_engine::area_shape_tube);
    CHECK(packed_tube.direction[1] == doctest::Approx(1.0f));
    CHECK(packed_tube.cone[0] == doctest::Approx(0.1f));

    // The disc: two radius axes, emitting along their cross product, its
    // face toward -X.
    const rendering_engine::gpu_local_light& packed_disc = local[2];
    CHECK(packed_disc.cone[3] == rendering_engine::area_shape_disc);
    CHECK(packed_disc.direction[3] == 1.0f);
    const math::vec3 disc_x{packed_disc.direction[0], packed_disc.direction[1], packed_disc.direction[2]};
    const math::vec3 disc_y{packed_disc.cone[0], packed_disc.cone[1], packed_disc.cone[2]};
    CHECK(math::length(disc_x) == doctest::Approx(0.5f));
    CHECK(math::length(disc_y) == doctest::Approx(0.5f));
    CHECK(math::cross(disc_x, disc_y).x == doctest::Approx(-0.25f));

    // The rect: half its width and height.
    const rendering_engine::gpu_local_light& packed_rect = local[3];
    CHECK(packed_rect.cone[3] == rendering_engine::area_shape_rect);
    CHECK(packed_rect.direction[1] == doctest::Approx(1.0f));
    CHECK(packed_rect.direction[3] == 0.0f);
}

TEST_CASE("light selection: an area light's relevance counts the area it shows")
{
    light_proxy rect;
    rect.type = light_type::rect;
    rect.width = 2.0f;
    rect.height = 0.5f;
    light_proxy disc;
    disc.type = light_type::disc;
    disc.radius = 1.0f;
    light_proxy tube;
    tube.type = light_type::tube;
    tube.length = 3.0f;
    tube.radius = 0.5f;
    const math::vec3 eye{0.0f, 0.0f, 0.0f};
    CHECK(rendering_engine::light_relevance(rect, eye) == doctest::Approx(1.0f));
    CHECK(rendering_engine::light_relevance(disc, eye) == doctest::Approx(math::pi));
    CHECK(rendering_engine::light_relevance(tube, eye) == doctest::Approx(3.0f + math::pi * 0.25f));
}

TEST_CASE("light selection: a disc's and a tube's settings and pose reach their proxies")
{
    // A node at (1, 2, 3) turned a quarter about +Z: its forward (+X) is
    // world +Y and its +Y is world -X.
    math::mat4 world{};
    world.m[0] = 0.0f;
    world.m[1] = 1.0f;
    world.m[4] = -1.0f;
    world.m[5] = 0.0f;
    world.m[10] = 1.0f;
    world.m[12] = 1.0f;
    world.m[13] = 2.0f;
    world.m[14] = 3.0f;
    world.m[15] = 1.0f;

    rendering_engine::disc_light disc;
    disc.radius = 0.25f;
    disc.two_sided = true;
    disc.range = 5.0f;
    light_proxy disc_proxy;
    rendering_engine::copy_light_settings(disc, disc_proxy);
    rendering_engine::place_light(world, disc_proxy);
    CHECK(disc_proxy.type == light_type::disc);
    CHECK(disc_proxy.radius == 0.25f);
    CHECK(disc_proxy.two_sided);
    CHECK(disc_proxy.range == 5.0f);
    CHECK_FALSE(disc_proxy.cast_shadow);
    CHECK(disc_proxy.position.z == doctest::Approx(3.0f));
    CHECK(disc_proxy.direction.y == doctest::Approx(1.0f));
    CHECK(disc_proxy.tangent.x == doctest::Approx(-1.0f));

    rendering_engine::tube_light tube;
    tube.length = 1.5f;
    tube.radius = 0.02f;
    light_proxy tube_proxy;
    rendering_engine::copy_light_settings(tube, tube_proxy);
    rendering_engine::place_light(world, tube_proxy);
    CHECK(tube_proxy.type == light_type::tube);
    CHECK(tube_proxy.length == 1.5f);
    CHECK(tube_proxy.radius == 0.02f);
    CHECK(tube_proxy.position.x == doctest::Approx(1.0f));
    CHECK(tube_proxy.tangent.x == doctest::Approx(-1.0f));
}

TEST_CASE("light selection: an area light's shadow renders five faces one-sided, six two-sided or as a tube")
{
    light_proxy rect;
    rect.type = light_type::rect;
    CHECK(rendering_engine::area_shadow_face_count(rect) == 5);
    rect.two_sided = true;
    CHECK(rendering_engine::area_shadow_face_count(rect) == 6);
    light_proxy disc;
    disc.type = light_type::disc;
    CHECK(rendering_engine::area_shadow_face_count(disc) == 5);
    light_proxy tube;
    tube.type = light_type::tube;
    CHECK(rendering_engine::area_shadow_face_count(tube) == 6);

    // Its penumbra size is the side of a square of the area it shows.
    rect.width = 2.0f;
    rect.height = 0.5f;
    CHECK(rendering_engine::area_light_size(rect) == doctest::Approx(1.0f));
    disc.radius = 1.0f;
    CHECK(rendering_engine::area_light_size(disc) == doctest::Approx(std::sqrt(math::pi)));
    light_proxy point;
    point.type = light_type::point;
    CHECK(rendering_engine::area_light_size(point) == 0.0f);
}

TEST_CASE("light selection: a shadowed area light's tile and penumbra reach its packed entry after the spots")
{
    light_set lights;
    lights.add(light_type::point, math::vec3{1.0f, 0.0f, 0.0f}, 4.0f);
    lights.add(light_type::spot, math::vec3{2.0f, 0.0f, 0.0f}, 4.0f);
    light_proxy& rect = lights.add(light_type::rect, math::vec3{3.0f, 0.0f, 0.0f}, 6.0f);
    rect.cast_shadow = true;
    lights.add(light_type::disc, math::vec3{4.0f, 0.0f, 0.0f}, 6.0f);

    view_lights selected;
    rendering_engine::select_view_lights(lights.enabled, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    REQUIRE(selected.shadow_casters.size() == 1);
    CHECK(selected.shadow_casters[0].light == &rect);
    CHECK(selected.shadow_casters[0].index == 0);
    CHECK(selected.first_shadow_caster(light_type::rect) == &selected.shadow_casters[0]);

    rendering_engine::gpu_lights block{};
    std::vector<rendering_engine::gpu_local_light> local;
    rendering_engine::pack_lights(selected, block, local);
    REQUIRE(local.size() == 4);
    // An area light carries no falloff terms: y waits for its penumbra.
    CHECK(local[2].attenuation[1] == 0.0f);
    CHECK(local[2].position[3] == -1.0f);

    // Area light 0 is local light 2, after the point and the spot.
    const std::array<rendering_engine::local_shadow_light, 1> shadows{{{2, 7, 1.5f}}};
    rendering_engine::set_shadow_tiles(shadows, local);
    CHECK(local[2].position[3] == 7.0f);
    CHECK(local[2].attenuation[1] == 1.5f);
    CHECK(local[3].position[3] == -1.0f);
    CHECK(local[3].attenuation[1] == 0.0f);
}
