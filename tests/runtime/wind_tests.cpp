// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <optional>

#include <nlohmann/json.hpp>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <core/time.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/wind/wind_field.hpp>
#include <runtime/components/wind_component.hpp>
#include <runtime/components/wind_zone_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/wind.hpp>

// Where the loaded scenes' wind comes from: the components, the one the game
// sets in their place, and the zones, over scenes no engine made.

namespace
{
    namespace math = core::math;

    struct wind_fixture
    {
        wind_fixture()
        {
            scenes.init();
        }

        ~wind_fixture()
        {
            scenes.quit();
        }

        wind_fixture(const wind_fixture&) = delete;
        wind_fixture& operator=(const wind_fixture&) = delete;
        wind_fixture(wind_fixture&&) = delete;
        wind_fixture& operator=(wind_fixture&&) = delete;

        // A node with a steady wind along +X at @p speed, the same at any height.
        runtime::node& add_wind(const char* name, float speed, runtime::node* parent = nullptr)
        {
            runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{name}, parent);
            owner.add_component(runtime::wind_component{steady(speed)});
            return owner;
        }

        static rendering_engine::wind_settings steady(float speed)
        {
            rendering_engine::wind_settings settings;
            settings.speed = speed;
            settings.gust_strength = 0.0f;
            settings.gust_turn = 0.0f;
            settings.height_exponent = 0.0f;
            return settings;
        }

        float speed_at(const math::dvec3& position) const
        {
            return math::length(wind.at(position));
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::wind_system wind;
    };

    constexpr const char* k_wind_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "breeze",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "wind", "fields": {"direction": [0, 2], "speed": 7.5, "gust_strength": 0.6,
                                            "gust_size": 25, "gust_turn": 12, "height_exponent": 0.2,
                                            "ground_height": 3, "seed": 9}}
            ]
        },
        {
            "id": 2,
            "name": "lee",
            "parent": null,
            "active": true,
            "transform": {"position": [10, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "wind_zone", "fields": {"shape": "sphere", "radius": 6, "falloff": 1.5,
                                                 "scale": 0.25, "turn": 45}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("wind: scenes without a wind component have none")
{
    wind_fixture fixture;
    fixture.wind.update(fixture.scenes, 1.0);
    CHECK_FALSE(fixture.wind.active());
    CHECK(fixture.wind.at(math::dvec3{1.0, 2.0, 3.0}) == math::vec3{});
    CHECK(fixture.wind.level(math::dvec3{1.0, 2.0, 3.0}) == 0.0f);

    // A zone alone makes none.
    fixture.scenes.persistent_scene()
        .create_node(core::string_id{"zone"})
        .add_component(runtime::wind_zone_component{.scale = 3.0f});
    fixture.wind.update(fixture.scenes, 2.0);
    CHECK(fixture.wind.at(math::dvec3{}) == math::vec3{});
}

TEST_CASE("wind: the first active wind component gives the scenes theirs")
{
    wind_fixture fixture;
    runtime::node& first = fixture.add_wind("first", 4.0f);
    fixture.add_wind("second", 9.0f);
    fixture.wind.update(fixture.scenes, 0.0);
    REQUIRE(fixture.wind.active());
    CHECK(fixture.speed_at(math::dvec3{}) == doctest::Approx(4.0f));
    CHECK(fixture.wind.level(math::dvec3{}) == doctest::Approx(0.2f));

    first.set_active(false);
    fixture.wind.update(fixture.scenes, 0.0);
    CHECK(fixture.speed_at(math::dvec3{}) == doctest::Approx(9.0f));

    // Its settings are read again on every update.
    first.set_active(true);
    first.get_component<runtime::wind_component>()->settings.speed = 6.0f;
    fixture.wind.update(fixture.scenes, 0.0);
    CHECK(fixture.speed_at(math::dvec3{}) == doctest::Approx(6.0f));
}

TEST_CASE("wind: a wind the game sets replaces the component's at once until it is cleared")
{
    wind_fixture fixture;
    fixture.add_wind("breeze", 4.0f);
    fixture.wind.update(fixture.scenes, 0.0);

    rendering_engine::wind_settings gale = wind_fixture::steady(18.0f);
    gale.direction = math::vec2{0.0f, -1.0f};
    fixture.wind.set(gale);
    CHECK(fixture.wind.is_set());
    CHECK(fixture.wind.at(math::dvec3{}).y == doctest::Approx(-18.0f));
    fixture.wind.update(fixture.scenes, 1.0);
    CHECK(fixture.wind.at(math::dvec3{}).y == doctest::Approx(-18.0f));

    fixture.wind.clear();
    CHECK_FALSE(fixture.wind.is_set());
    CHECK(fixture.wind.at(math::dvec3{}).x == doctest::Approx(4.0f));

    // Without a component it stops.
    wind_fixture empty;
    empty.wind.set(gale);
    CHECK(empty.wind.active());
    empty.wind.clear();
    CHECK_FALSE(empty.wind.active());
}

TEST_CASE("wind: a wind turned step by step turns smoothly")
{
    wind_fixture fixture;
    rendering_engine::wind_settings settings;
    settings.speed = 15.0f;
    settings.gust_strength = 1.0f;
    settings.gust_size = 30.0f;
    const math::dvec3 point{12.0, 34.0, 2.0};
    fixture.wind.update(fixture.scenes, 100.0);
    fixture.wind.set(settings);
    math::vec3 last = fixture.wind.at(point);
    float largest = 0.0f;
    for (int step = 1; step <= 600; ++step)
    {
        const float angle = math::pi * static_cast<float>(step) / 600.0f;
        settings.direction = math::vec2{std::cos(angle), std::sin(angle)};
        settings.speed = 15.0f - 5.0f * static_cast<float>(step) / 600.0f;
        fixture.wind.update(fixture.scenes, 100.0 + static_cast<double>(step) / 60.0);
        fixture.wind.set(settings);
        const math::vec3 now = fixture.wind.at(point);
        largest = std::max(largest, math::length(now - last));
        last = now;
    }
    CHECK(largest < 0.6f);
}

TEST_CASE("wind: a zone component takes its place, turn and size from its node")
{
    wind_fixture fixture;
    fixture.add_wind("breeze", 10.0f);
    runtime::node& wall = fixture.scenes.persistent_scene().create_node(core::string_id{"wall"});
    wall.transform.set_position(math::vec3{100.0f, 0.0f, 0.0f});
    // A quarter turn about the up axis and twice the size along its own X.
    wall.transform.set_rotation(math::vec3{0.0f, 0.0f, math::pi / 2.0f});
    wall.transform.set_scale(math::vec3{2.0f, 1.0f, 1.0f});
    runtime::wind_zone_component* zone = wall.add_component(runtime::wind_zone_component{});
    REQUIRE(zone != nullptr);
    zone->half_extents = math::vec3{5.0f, 1.0f, 3.0f};
    zone->falloff = 2.0f;
    zone->scale = 0.0f;

    fixture.wind.update(fixture.scenes, 0.0);
    CHECK(fixture.speed_at(math::dvec3{100.0, 9.9, 0.0}) == doctest::Approx(0.0f));
    CHECK(fixture.speed_at(math::dvec3{100.0, 11.0, 0.0}) == doctest::Approx(5.0f));
    CHECK(fixture.speed_at(math::dvec3{102.0, 0.0, 0.0}) == doctest::Approx(5.0f));
    CHECK(fixture.speed_at(math::dvec3{104.0, 0.0, 0.0}) == doctest::Approx(10.0f));

    // A sphere grows by its node's largest axis.
    zone->shape = runtime::wind_zone_shape::sphere;
    zone->radius = 4.0f;
    zone->falloff = 0.0f;
    fixture.wind.update(fixture.scenes, 0.0);
    CHECK(fixture.speed_at(math::dvec3{92.5, 0.0, 0.0}) == doctest::Approx(0.0f));
    CHECK(fixture.speed_at(math::dvec3{91.5, 0.0, 0.0}) == doctest::Approx(10.0f));

    // An inactive one changes nothing.
    wall.set_active(false);
    fixture.wind.update(fixture.scenes, 0.0);
    CHECK(fixture.speed_at(math::dvec3{100.0, 0.0, 0.0}) == doctest::Approx(10.0f));
}

TEST_CASE("wind: the frame is drawn with the wind of the time its poses are blended at")
{
    wind_fixture fixture;
    core::time clock{0.25};
    clock.accumulate(0.625);
    while (clock.next_fixed_step())
    {
    }
    REQUIRE(clock.fixed_time() == 0.5);
    REQUIRE(clock.interpolation_alpha() == doctest::Approx(0.5));

    runtime::extract_wind(fixture.scenes, fixture.wind, clock);
    CHECK_FALSE(fixture.world.wind().active());

    fixture.add_wind("breeze", 10.0f);
    runtime::extract_wind(fixture.scenes, fixture.wind, clock);
    CHECK(fixture.wind.time() == 0.5);
    CHECK(fixture.world.wind_time() == doctest::Approx(0.375));
    CHECK(fixture.world.wind().active());
    CHECK(fixture.world.wind().settings().speed == 10.0f);
}

TEST_CASE("wind: a scene file reads and saves the wind and its zones")
{
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_wind_scene);
    REQUIRE(document.has_value());
    wind_fixture fixture;
    runtime::scene& scene = fixture.scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* breeze = scene.find(core::string_id{"breeze"});
    REQUIRE(breeze != nullptr);
    const runtime::wind_component* wind = breeze->get_component<runtime::wind_component>();
    REQUIRE(wind != nullptr);
    CHECK(wind->settings.direction == math::vec2{0.0f, 2.0f});
    CHECK(wind->settings.speed == 7.5f);
    CHECK(wind->settings.gust_strength == doctest::Approx(0.6f));
    CHECK(wind->settings.gust_size == 25.0f);
    CHECK(wind->settings.gust_turn == 12.0f);
    CHECK(wind->settings.height_exponent == doctest::Approx(0.2f));
    CHECK(wind->settings.ground_height == 3.0f);
    CHECK(wind->settings.seed == 9);

    runtime::node* lee = scene.find(core::string_id{"lee"});
    REQUIRE(lee != nullptr);
    const runtime::wind_zone_component* zone = lee->get_component<runtime::wind_zone_component>();
    REQUIRE(zone != nullptr);
    CHECK(zone->shape == runtime::wind_zone_shape::sphere);
    CHECK(zone->radius == 6.0f);
    CHECK(zone->falloff == 1.5f);
    CHECK(zone->scale == 0.25f);
    CHECK(zone->turn == 45.0f);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& fields = saved["nodes"][0]["components"][0]["fields"];
    CHECK(saved["nodes"][0]["components"][0]["type"] == "wind");
    CHECK(fields["direction"][1].get<double>() == 2.0);
    CHECK(fields["speed"].get<double>() == 7.5);
    CHECK(fields["gust_size"].get<double>() == 25.0);
    CHECK(fields["seed"].get<int>() == 9);
    const nlohmann::json& zone_fields = saved["nodes"][1]["components"][0]["fields"];
    CHECK(saved["nodes"][1]["components"][0]["type"] == "wind_zone");
    CHECK(zone_fields["shape"] == "sphere");
    CHECK(zone_fields["radius"].get<double>() == 6.0);
    CHECK(zone_fields["turn"].get<double>() == 45.0);
}
