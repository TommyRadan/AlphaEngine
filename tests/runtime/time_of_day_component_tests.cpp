// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <variant>

#include <core/ephemeris.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/components/time_of_day_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

// The time of day against an engine constructed without init, with only its
// scenes and save games up; the cases advance it by hand, as the engine's
// time_of_day system would.

namespace
{
    // Mount Everest, on the day of the June solstice of 2024: the sun rises at 23:17 UTC of the day before, stands
    // highest at 06:14 and sets at 13:12 (United States Naval Observatory, Astronomical Applications API).
    constexpr core::geographic_place everest{27.9881, 86.9250};
    constexpr core::calendar_date solstice{2024, 6, 21};

    struct engine_fixture
    {
        engine_fixture()
        {
            engine.scenes->init();
            engine.saves->init(engine.services(), directory.path() / "saves");
        }

        ~engine_fixture()
        {
            engine.saves->quit();
            engine.scenes->quit();
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;

        runtime::scene& scene()
        {
            return engine.scenes->persistent_scene();
        }

        runtime::node& add_light(const char* name, runtime::node* parent = nullptr)
        {
            runtime::node& owner = scene().create_node(core::string_id{name}, parent);
            owner.add_component(runtime::light_component{std::make_unique<rendering_engine::directional_light>()});
            return owner;
        }

        // A time of day over Everest at @p hours on the solstice, held, naming the lights "sun" and "moon".
        runtime::time_of_day_component& add_time_of_day(double hours)
        {
            runtime::time_of_day_component made;
            REQUIRE(made.set_date(solstice));
            REQUIRE(made.set_hours(hours));
            REQUIRE(made.set_place(everest));
            REQUIRE(made.set_time_scale(0.0));
            made.sun = "sun";
            made.moon = "moon";
            made.sun_intensity = 4.0f;
            made.moon_intensity = 0.5f;
            runtime::node& owner = scene().create_node(core::string_id{"sky"});
            return *owner.add_component(made);
        }

        void tick(double seconds = 0.0)
        {
            runtime::tick_times_of_day(*engine.scenes, seconds);
            engine.scenes->propagate_transforms();
        }

        tests::temporary_directory directory;
        runtime::engine engine{runtime::engine_settings{}};
    };

    float intensity(runtime::node& owner)
    {
        return owner.get_component<runtime::light_component>()->get()->intensity;
    }

    // The way a light on @p owner travels: its node's world +X axis.
    core::math::vec3 travel(const runtime::node& owner)
    {
        const core::math::dmat4& world = owner.world_matrix();
        return core::math::normalize(core::math::vec3{core::math::dvec3{world.m[0], world.m[1], world.m[2]}});
    }
} // namespace

TEST_CASE("time of day: the time advances by game time at its scale and carries into the next day")
{
    engine_fixture fixture;
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(23.5);

    fixture.tick(60.0);
    CHECK(time_of_day.date() == solstice);
    CHECK(time_of_day.hours() == doctest::Approx(23.5));

    REQUIRE(time_of_day.set_time_scale(1.0));
    fixture.tick(60.0);
    CHECK(time_of_day.hours() == doctest::Approx(23.5 + 1.0 / 60.0));

    // A day a minute: a quarter minute is six hours.
    REQUIRE(time_of_day.set_time_scale(1440.0));
    fixture.tick(15.0);
    CHECK(time_of_day.date() == core::calendar_date{2024, 6, 22});
    CHECK(time_of_day.hours() == doctest::Approx(5.5 + 1.0 / 60.0));
}

TEST_CASE("time of day: a day in frames keeps the time to a millisecond")
{
    engine_fixture fixture;
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(0.0);
    REQUIRE(time_of_day.set_time_scale(1440.0));
    const double begin = time_of_day.unix_time();
    for (int frame = 0; frame < 3600; ++frame)
    {
        fixture.tick(1.0 / 60.0);
    }
    CHECK(std::abs(time_of_day.unix_time() - begin - core::seconds_per_day) < 1e-3);
}

TEST_CASE("time of day: setting the date or the hours keeps the other")
{
    runtime::time_of_day_component time_of_day;
    CHECK(time_of_day.date() == core::calendar_date{2024, 3, 20});
    CHECK(time_of_day.hours() == 12.0);

    REQUIRE(time_of_day.set_hours(6.25));
    REQUIRE(time_of_day.set_date({1999, 12, 31}));
    CHECK(time_of_day.date() == core::calendar_date{1999, 12, 31});
    CHECK(time_of_day.hours() == doctest::Approx(6.25));

    // The day's end is the next one's midnight.
    REQUIRE(time_of_day.set_hours(24.0));
    CHECK(time_of_day.date() == core::calendar_date{2000, 1, 1});
    CHECK(time_of_day.hours() == 0.0);
}

TEST_CASE("time of day: a value out of range is refused and changes nothing")
{
    runtime::time_of_day_component time_of_day;
    const double before = time_of_day.unix_time();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();

    CHECK_FALSE(time_of_day.set_date({2023, 2, 29}));
    CHECK_FALSE(time_of_day.set_hours(-0.5));
    CHECK_FALSE(time_of_day.set_hours(24.5));
    CHECK_FALSE(time_of_day.set_hours(nan));
    CHECK_FALSE(time_of_day.set_unix_time(infinity));
    CHECK_FALSE(time_of_day.set_unix_time(nan));
    CHECK(time_of_day.unix_time() == before);

    CHECK_FALSE(time_of_day.set_time_scale(-1.0));
    CHECK_FALSE(time_of_day.set_time_scale(infinity));
    CHECK(time_of_day.time_scale() == 1.0);

    CHECK_FALSE(time_of_day.set_place({90.5, 0.0}));
    CHECK_FALSE(time_of_day.set_place({0.0, 180.5}));
    CHECK_FALSE(time_of_day.set_place({nan, 0.0}));
    CHECK(time_of_day.place().latitude == 0.0);
}

TEST_CASE("time of day: the time holds at the calendar's end")
{
    engine_fixture fixture;
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(0.0);
    REQUIRE(time_of_day.set_date({9999, 12, 31}));
    REQUIRE(time_of_day.set_time_scale(1e12));
    fixture.tick(1.0);
    CHECK(time_of_day.date() == core::calendar_date{9999, 12, 31});
    fixture.tick(1.0);
    CHECK(time_of_day.date() == core::calendar_date{9999, 12, 31});
}

TEST_CASE("time of day: the lights shine from the sun and the moon, whatever their nodes hang under")
{
    engine_fixture fixture;
    runtime::node& sun = fixture.add_light("sun");
    // Turned, stretched and far from the origin.
    runtime::node& arm = fixture.scene().create_node(core::string_id{"arm"});
    arm.transform.set_position(core::math::dvec3{40000.0, -9000.0, 120.0});
    arm.transform.set_quaternion(core::math::quat_from_euler(core::math::vec3{0.4f, -0.7f, 1.9f}));
    arm.transform.set_scale(core::math::vec3{1.0f, 3.0f, 0.5f});
    runtime::node& moon = fixture.add_light("moon", &arm);
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(0.0);

    for (const double hours : {0.0, 3.0, 6.25, 9.0, 13.0, 18.0, 23.0})
    {
        CAPTURE(hours);
        REQUIRE(time_of_day.set_hours(hours));
        fixture.tick();
        CHECK(core::math::length(travel(sun) + time_of_day.sun_position().direction) < 1e-4f);
        CHECK(core::math::length(travel(moon) + time_of_day.moon_position().sky.direction) < 1e-4f);
    }

    // Early in the morning the sun stands in the east, so its light travels west, and downward.
    REQUIRE(time_of_day.set_hours(0.5));
    fixture.tick();
    CHECK(travel(sun).x < -0.8f);
    CHECK(travel(sun).z < 0.0f);
    REQUIRE(time_of_day.set_hours(12.5));
    fixture.tick();
    CHECK(travel(sun).x > 0.8f);
    CHECK(travel(sun).z < 0.0f);
}

TEST_CASE("time of day: without an atmosphere the sun dims toward the horizon and is out below it")
{
    engine_fixture fixture;
    runtime::node& sun = fixture.add_light("sun");
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(6.0 + 14.0 / 60.0);

    fixture.tick();
    const float noon = intensity(sun);
    CHECK(noon == doctest::Approx(4.0f).epsilon(0.01));
    REQUIRE(time_of_day.set_hours(12.0));
    fixture.tick();
    const float afternoon = intensity(sun);
    CHECK(afternoon < noon);
    CHECK(afternoon > 0.0f);
    REQUIRE(time_of_day.set_hours(13.0));
    fixture.tick();
    CHECK(intensity(sun) < 0.5f * afternoon);
    // Sunset is at 13:12.
    REQUIRE(time_of_day.set_hours(13.5));
    fixture.tick();
    CHECK(intensity(sun) == 0.0f);
}

TEST_CASE("time of day: with an atmosphere the sun lights the sky until twilight ends")
{
    engine_fixture fixture;
    runtime::node& sun = fixture.add_light("sun");
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(13.0);
    rendering_engine::atmosphere_settings atmosphere;
    atmosphere.enabled = true;
    REQUIRE(fixture.scene().world() != nullptr);
    fixture.scene().world()->set_atmosphere(atmosphere);

    // Before and just after sunset the air, not the component, dims it.
    for (const double hours : {13.0, 13.5})
    {
        CAPTURE(hours);
        REQUIRE(time_of_day.set_hours(hours));
        fixture.tick();
        CHECK(intensity(sun) == 4.0f);
    }
    REQUIRE(time_of_day.set_hours(18.25));
    fixture.tick();
    CHECK(time_of_day.sun_position().altitude < -18.0);
    CHECK(intensity(sun) == 0.0f);
}

TEST_CASE("time of day: the moon shines by its lit part while it is up")
{
    engine_fixture fixture;
    runtime::node& moon = fixture.add_light("moon");
    // The day before the full moon, which stands highest at 17:57.
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(17.95);
    rendering_engine::atmosphere_settings atmosphere;
    atmosphere.enabled = true;
    fixture.scene().world()->set_atmosphere(atmosphere);

    fixture.tick();
    CHECK(intensity(moon) == doctest::Approx(0.5f).epsilon(0.01));
    // It is down at noon.
    REQUIRE(time_of_day.set_hours(6.0));
    fixture.tick();
    CHECK(intensity(moon) == 0.0f);

    // The first quarter, a week before: half as bright.
    REQUIRE(time_of_day.set_date({2024, 6, 14}));
    REQUIRE(time_of_day.set_hours(12.0));
    fixture.tick();
    CHECK(intensity(moon) == doctest::Approx(0.25f).epsilon(0.1));

    // Without the atmosphere the air's dimming is the component's.
    const float outside = intensity(moon);
    fixture.scene().world()->set_atmosphere({});
    fixture.tick();
    CHECK(intensity(moon) < outside);
    CHECK(intensity(moon) > 0.0f);
}

TEST_CASE("time of day: a held time leaves the lights' nodes settled, and a light may come and go")
{
    engine_fixture fixture;
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(3.0);
    // No light yet, and a node of the name without one.
    fixture.tick();
    runtime::node& bare = fixture.scene().create_node(core::string_id{"moon"});
    fixture.tick();
    CHECK(travel(bare).x == 1.0f);

    runtime::node& sun = fixture.add_light("sun");
    fixture.tick();
    CHECK(core::math::length(travel(sun) + time_of_day.sun_position().direction) < 1e-4f);
    const std::uint64_t settled = sun.world_version();
    for (int frame = 0; frame < 3; ++frame)
    {
        fixture.tick(1.0 / 60.0);
    }
    CHECK(sun.world_version() == settled);

    fixture.scene().destroy_node(sun);
    fixture.engine.scenes->apply_deferred();
    fixture.tick();
}

TEST_CASE("time of day: a disabled node's time of day holds its time and its lights")
{
    engine_fixture fixture;
    runtime::node& sun = fixture.add_light("sun");
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(3.0);
    REQUIRE(time_of_day.set_time_scale(1440.0));
    CHECK(runtime::find_time_of_day(*fixture.engine.scenes) == &time_of_day);

    fixture.scene().find(core::string_id{"sky"})->set_active(false);
    const float before = intensity(sun);
    fixture.tick(1.0);
    CHECK(time_of_day.hours() == doctest::Approx(3.0));
    CHECK(intensity(sun) == before);
    CHECK(runtime::find_time_of_day(*fixture.engine.scenes) == nullptr);
}

TEST_CASE("time of day: a scene file and a clone keep every setting")
{
    engine_fixture fixture;
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(17.75);
    REQUIRE(time_of_day.set_time_scale(720.0));
    runtime::node& sky = *fixture.scene().find(core::string_id{"sky"});

    const auto check_same = [&time_of_day](const runtime::time_of_day_component* copy)
    {
        REQUIRE(copy != nullptr);
        CHECK(copy->date() == solstice);
        CHECK(copy->hours() == doctest::Approx(17.75));
        CHECK(copy->place().latitude == doctest::Approx(everest.latitude));
        CHECK(copy->place().longitude == doctest::Approx(everest.longitude));
        CHECK(copy->time_scale() == 720.0);
        CHECK(copy->sun == "sun");
        CHECK(copy->moon == "moon");
        CHECK(copy->sun_intensity == time_of_day.sun_intensity);
        CHECK(copy->moon_intensity == time_of_day.moon_intensity);
    };
    check_same(fixture.scene().clone(sky).get_component<runtime::time_of_day_component>());

    const std::filesystem::path path = fixture.directory.path() / "sky.scene.json";
    REQUIRE(runtime::save_scene(fixture.scene(), path));
    CHECK(tests::read_file(path).find("\"2024-06-21\"") != std::string::npos);
    runtime::scene* loaded = runtime::load_scene(*fixture.engine.scenes, path, true);
    REQUIRE(loaded != nullptr);
    runtime::node* loaded_sky = loaded->find(core::string_id{"sky"});
    REQUIRE(loaded_sky != nullptr);
    check_same(loaded_sky->get_component<runtime::time_of_day_component>());
}

TEST_CASE("time of day: a field set through reflection is held to its range")
{
    engine_fixture fixture;
    runtime::time_of_day_component& time_of_day = fixture.add_time_of_day(17.75);
    const runtime::type_info* type = runtime::default_type_registry().find("time_of_day");
    REQUIRE(type != nullptr);
    CHECK(type->saved);
    const auto set = [&](const char* name, const runtime::field_value& value)
    {
        const runtime::field_info* field = type->find_field(name);
        REQUIRE_MESSAGE(field != nullptr, name);
        return field->set(&time_of_day, value, nullptr);
    };

    CHECK(set("date", std::string{"1953-05-29"}));
    CHECK(time_of_day.date() == core::calendar_date{1953, 5, 29});
    CHECK(time_of_day.hours() == doctest::Approx(17.75));
    CHECK_FALSE(set("date", std::string{"1953-02-29"}));
    CHECK_FALSE(set("date", std::string{"tomorrow"}));
    CHECK(set("hours", 5.75f));
    CHECK_FALSE(set("hours", 25.0f));
    CHECK_FALSE(set("latitude", 91.0f));
    CHECK_FALSE(set("longitude", -181.0f));
    CHECK_FALSE(set("time_scale", -1.0f));
    CHECK(time_of_day.date() == core::calendar_date{1953, 5, 29});
    CHECK(time_of_day.hours() == doctest::Approx(5.75));
    CHECK(time_of_day.place().latitude == everest.latitude);
}

TEST_CASE("time of day: a save game brings back the date, the time and the scale")
{
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {"id": 1, "name": "sky", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "save", "fields": {}},
                        {"type": "time_of_day",
                         "fields": {"date": "2024-06-21", "hours": 20.0, "latitude": 27.9881, "longitude": 86.925,
                                    "time_scale": 1440.0, "sun": "sun"}}]}
    ]
}
)");
    const auto time_of_day_of = [&fixture]() -> runtime::time_of_day_component&
    {
        runtime::time_of_day_component* found = runtime::find_time_of_day(*fixture.engine.scenes);
        REQUIRE(found != nullptr);
        return *found;
    };
    REQUIRE(runtime::load_scene(*fixture.engine.scenes, level) != nullptr);

    // Past midnight, ten minutes to the day.
    fixture.tick(15.0);
    REQUIRE(time_of_day_of().set_time_scale(144.0));
    std::string error;
    const std::optional<runtime::save_document> captured = fixture.engine.saves->capture(&error);
    REQUIRE_MESSAGE(captured.has_value(), error);
    const std::optional<runtime::save_document> save = runtime::save_document::parse(captured->to_string());
    REQUIRE(save.has_value());

    REQUIRE(time_of_day_of().set_date({1953, 5, 29}));
    REQUIRE(time_of_day_of().set_hours(1.0));
    REQUIRE(fixture.engine.saves->restore(*save, &error));
    const runtime::time_of_day_component& restored = time_of_day_of();
    CHECK(restored.date() == core::calendar_date{2024, 6, 22});
    CHECK(restored.hours() == doctest::Approx(2.0));
    CHECK(restored.time_scale() == 144.0);
    // The level's own, which the save leaves out.
    CHECK(restored.place().longitude == doctest::Approx(86.925));
    CHECK(restored.sun == "sun");
}
