// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

#include <core/math/mat4.hpp>
#include <core/math/math.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/lighting/dynamic_irradiance.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/lighting/traced_lights.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace
{
    namespace re = rendering_engine;
    namespace math = core::math;

    uint32_t bits(float value)
    {
        return std::bit_cast<uint32_t>(value);
    }

    re::dynamic_irradiance_slot room_slot()
    {
        re::dynamic_irradiance_slot slot{};
        slot.counts = {5, 3, 2};
        slot.size = math::vec3{4.0f, 2.0f, 1.0f};
        slot.page = 3;
        slot.tiles_across = 6;
        return slot;
    }
} // namespace

TEST_CASE("dynamic irradiance: the schedule walks the probes in batches of the budget")
{
    re::probe_update_schedule schedule;
    re::probe_batch batch = schedule.next(10, 4);
    CHECK(batch.first == 0);
    CHECK(batch.count == 4);
    CHECK(batch.fresh);
    batch = schedule.next(10, 4);
    CHECK(batch.first == 4);
    CHECK(batch.count == 4);
    CHECK(batch.fresh);
    // The last batch stops at the last probe; every probe has then been updated once.
    batch = schedule.next(10, 4);
    CHECK(batch.first == 8);
    CHECK(batch.count == 2);
    CHECK(batch.fresh);
    CHECK(schedule.rounds() == 1);
    batch = schedule.next(10, 4);
    CHECK(batch.first == 0);
    CHECK(batch.count == 4);
    CHECK_FALSE(batch.fresh);
}

TEST_CASE("dynamic irradiance: a volume under the budget is updated whole every frame")
{
    re::probe_update_schedule schedule;
    for (int frame = 0; frame < 3; ++frame)
    {
        const re::probe_batch batch = schedule.next(6, 256);
        CHECK(batch.first == 0);
        CHECK(batch.count == 6);
        CHECK(batch.fresh == (frame == 0));
    }
    CHECK(schedule.rounds() == 3);
}

TEST_CASE("dynamic irradiance: the schedule starts over when reset and follows a smaller volume")
{
    re::probe_update_schedule schedule;
    (void)schedule.next(10, 4);
    (void)schedule.next(10, 4);
    (void)schedule.next(10, 4);
    schedule.reset();
    re::probe_batch batch = schedule.next(10, 4);
    CHECK(batch.first == 0);
    CHECK(batch.fresh);

    // A cursor past a volume that shrank goes back to its first probe.
    (void)schedule.next(10, 4);
    batch = schedule.next(5, 4);
    CHECK(batch.first == 0);
    CHECK(batch.count == 4);

    // Nothing to update leaves the schedule as it was.
    batch = schedule.next(0, 4);
    CHECK(batch.count == 0);
    batch = schedule.next(5, 0);
    CHECK(batch.count == 0);
}

TEST_CASE("dynamic irradiance: each volume gets an equal share of the budget, at least one")
{
    CHECK(re::share_probe_budget(256, 0) == 0);
    CHECK(re::share_probe_budget(256, 1) == 256);
    CHECK(re::share_probe_budget(256, 3) == 85);
    CHECK(re::share_probe_budget(2, 5) == 1);
}

TEST_CASE("dynamic irradiance: the parameter block holds the pose, the grid and the batch")
{
    re::dynamic_irradiance_slot slot = room_slot();
    // Turned a quarter about z, scaled by 2 and moved: the block keeps the
    // turn and the move, not the scale.
    math::mat4 world{1.0f};
    world.m[0] = 0.0f;
    world.m[1] = 2.0f;
    world.m[4] = -2.0f;
    world.m[5] = 0.0f;
    world.m[10] = 2.0f;
    world.m[12] = 1.0f;
    world.m[13] = 2.0f;
    world.m[14] = 3.0f;
    slot.world = world;
    slot.uploads = 7;

    const re::probe_batch fresh{4, 8, true};
    const auto params = re::pack_dynamic_irradiance_params(slot, fresh, 99, 2, math::vec3{0.1f, 0.2f, 0.3f});
    // Row 0 maps local x to world: local +y goes to world -x.
    CHECK(params[0] == doctest::Approx(0.0f));
    CHECK(params[1] == doctest::Approx(-1.0f));
    CHECK(params[2] == doctest::Approx(0.0f));
    CHECK(params[3] == doctest::Approx(1.0f));
    CHECK(params[4] == doctest::Approx(1.0f));
    CHECK(params[5] == doctest::Approx(0.0f));
    CHECK(params[7] == doctest::Approx(2.0f));
    CHECK(params[10] == doctest::Approx(1.0f));
    CHECK(params[11] == doctest::Approx(3.0f));
    CHECK(bits(params[12]) == 5u);
    CHECK(bits(params[13]) == 3u);
    CHECK(bits(params[14]) == 2u);
    CHECK(bits(params[15]) == 3u);
    CHECK(params[16] == doctest::Approx(4.0f));
    CHECK(params[17] == doctest::Approx(2.0f));
    CHECK(params[18] == doctest::Approx(1.0f));
    CHECK(bits(params[19]) == 6u);
    CHECK(bits(params[20]) == 4u);
    CHECK(bits(params[21]) == 8u);
    CHECK(bits(params[22]) == 99u);
    CHECK(bits(params[23]) == 2u);
    CHECK(params[24] == doctest::Approx(0.1f));
    CHECK(params[26] == doctest::Approx(0.3f));
    // A fresh batch keeps nothing of what its texels held.
    CHECK(params[27] == 0.0f);
    // Cells 1 x 1 x 1: the rays reach one and a half diagonals.
    CHECK(params[28] == doctest::Approx(1.5f * std::sqrt(3.0f)));
    CHECK(params[29] == doctest::Approx(0.02f));
    CHECK(params[30] == doctest::Approx(re::dynamic_irradiance_distance_exponent));

    const re::probe_batch later{0, 8, false};
    const auto blended = re::pack_dynamic_irradiance_params(slot, later, 1, 0, math::vec3{});
    CHECK(blended[27] == doctest::Approx(re::dynamic_irradiance_hysteresis));
}

TEST_CASE("traced lights: each kind of light is packed, and the ambient is not")
{
    re::light_proxy ambient{};
    ambient.type = re::light_type::ambient;
    CHECK_FALSE(re::pack_traced_light(ambient).has_value());

    re::light_proxy sun{};
    sun.type = re::light_type::directional;
    sun.color = math::vec3{1.0f, 0.5f, 0.25f};
    sun.intensity = 4.0f;
    sun.direction = math::vec3{0.0f, 0.0f, -2.0f};
    const auto traced_sun = re::pack_traced_light(sun);
    REQUIRE(traced_sun.has_value());
    CHECK(traced_sun->type == 1u);
    CHECK(traced_sun->color[0] == doctest::Approx(4.0f));
    CHECK(traced_sun->color[2] == doctest::Approx(1.0f));
    CHECK(traced_sun->direction_outer[2] == doctest::Approx(-1.0f));

    // A directional light without a direction would light with NaN.
    sun.direction = math::vec3{0.0f, 0.0f, 0.0f};
    CHECK_FALSE(re::pack_traced_light(sun).has_value());

    re::light_proxy lamp{};
    lamp.type = re::light_type::point;
    lamp.position = math::vec3{1.0f, 2.0f, 3.0f};
    lamp.range = 5.0f;
    lamp.direction = math::vec3{0.0f, 0.0f, 0.0f};
    const auto traced_lamp = re::pack_traced_light(lamp);
    REQUIRE(traced_lamp.has_value());
    CHECK(traced_lamp->type == 2u);
    CHECK(traced_lamp->position_range[1] == doctest::Approx(2.0f));
    CHECK(traced_lamp->position_range[3] == doctest::Approx(5.0f));
    CHECK(traced_lamp->attenuation_inner[2] == doctest::Approx(lamp.quadratic_attenuation));

    re::light_proxy panel{};
    panel.type = re::light_type::rect;
    panel.direction = math::vec3{0.0f, 0.0f, -1.0f};
    panel.tangent = math::vec3{1.0f, 0.0f, 0.0f};
    panel.width = 2.0f;
    panel.height = 4.0f;
    panel.two_sided = true;
    const auto traced_panel = re::pack_traced_light(panel);
    REQUIRE(traced_panel.has_value());
    CHECK(traced_panel->type == 4u);
    CHECK(traced_panel->direction_outer[0] == doctest::Approx(1.0f));
    CHECK(traced_panel->direction_outer[3] == 1.0f);
    // The half height along forward x across: (0, 0, -1) x (1, 0, 0) = (0, -1, 0).
    CHECK(traced_panel->attenuation_inner[1] == doctest::Approx(-2.0f));
}

TEST_CASE("traced lights: the traced lights keep their order and the ambient ones sum into the sky")
{
    re::light_proxy ambient{};
    ambient.type = re::light_type::ambient;
    ambient.color = math::vec3{0.5f, 0.5f, 0.5f};
    ambient.intensity = 2.0f;
    re::light_proxy lamp{};
    lamp.type = re::light_type::point;
    re::light_proxy sun{};
    sun.type = re::light_type::directional;
    const std::array<const re::light_proxy*, 4> lights{&ambient, &lamp, nullptr, &sun};
    std::vector<re::traced_light> traced;
    re::pack_traced_lights(lights, traced);
    REQUIRE(traced.size() == 2);
    CHECK(traced[0].type == 2u);
    CHECK(traced[1].type == 1u);
    const math::vec3 sky = re::traced_ambient(lights);
    CHECK(sky.x == doctest::Approx(1.0f));
    CHECK(sky.z == doctest::Approx(1.0f));
}

TEST_CASE("ray tracing scene: a surface holds the normal matrix's rows and the colours")
{
    math::mat4 normal{1.0f};
    // Column 0 is (0, 1, 0): object x maps to world y.
    normal.m[0] = 0.0f;
    normal.m[1] = 1.0f;
    normal.m[4] = -1.0f;
    normal.m[5] = 0.0f;
    const re::ray_tracing_surface surface =
        re::pack_ray_tracing_surface(normal, math::vec3{0.2f, 0.4f, 0.6f}, math::vec3{1.0f, 0.0f, 0.0f}, 42);
    // Row 1 is (1, 0, 0): world y takes object x.
    CHECK(surface.normal_rows[4] == doctest::Approx(1.0f));
    CHECK(surface.normal_rows[1] == doctest::Approx(-1.0f));
    CHECK(surface.normal_rows[10] == doctest::Approx(1.0f));
    CHECK(surface.normal_rows[3] == 0.0f);
    CHECK(surface.albedo[1] == doctest::Approx(0.4f));
    CHECK(surface.emission[0] == doctest::Approx(1.0f));
    CHECK(surface.first_triangle == 42u);
}

TEST_CASE("ray tracing scene: a material it does not know is a mid grey")
{
    math::vec3 albedo{};
    math::vec3 emission{1.0f, 1.0f, 1.0f};
    re::ray_tracing_surface_colors(nullptr, albedo, emission);
    CHECK(albedo.x == doctest::Approx(0.5f));
    CHECK(emission.x == 0.0f);
}
