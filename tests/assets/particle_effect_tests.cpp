// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/particle_effect.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    constexpr const char* fire = R"({
        "parameters": { "intensity": 1.5, "tint": [1, 0.5, 0.25, 1], "target": [0, 0, 2] },
        "emitters": [
            {
                "name": "flames",
                "max_particles": 40000,
                "duration": 2.0, "looping": false, "start_delay": 0.5,
                "rate": 12000,
                "bursts": [ { "time": 0.25, "count": 400, "cycles": 3, "interval": 0.1 } ],
                "shape": { "type": "disc", "radius": 0.4, "surface": true, "spread": 12, "radial": true },
                "lifetime": [0.6, 1.2], "speed": 2.0, "size": [0.15, 0.3],
                "rotation": [0, 360], "angular_velocity": [-90, 90],
                "color": [[4.0, 1.6, 0.4, 1.0], [5.0, 2.4, 0.6, 0.5]],
                "color_over_life": [ { "time": 0.0, "value": [1, 1, 1, 0] },
                                     { "time": 1.0, "value": [0.5, 0.25, 0, 0] } ],
                "size_over_life": [ { "time": 0.0, "value": 0.5 }, { "time": 1.0, "value": 1.5 } ],
                "forces": { "gravity": [0, 0, 1.5], "drag": 0.8, "wind": 0.4,
                            "noise": { "strength": 2.0, "frequency": 0.9, "scroll": 0.6 },
                            "attractors": [ { "position": [0, 0, 2], "strength": 3, "radius": 4 } ] },
                "collision": { "bounce": 0.4, "friction": 0.2, "radius_scale": 0.5 },
                "space": "local",
                "render": { "mode": "stretched", "texture": "textures/flame.png",
                            "flipbook": { "columns": 4, "rows": 2, "fps": 12, "over_life": true, "random_start": true },
                            "blend": "premultiplied", "lit": true, "softness": 0.3, "sort": true, "stretch": 0.05 },
                "bindings": { "rate": "intensity", "color": "tint", "attractor_position": "target" },
                "seed": 17
            }
        ]
    })";
} // namespace

TEST_CASE("particle effect: a file's parameters and every key of an emitter are read")
{
    const std::optional<assets::particle_effect> effect = assets::parse_particle_effect(fire, "fire.particles.json");
    REQUIRE(effect.has_value());

    REQUIRE(effect->parameters.size() == 3);
    const auto intensity = assets::find_particle_parameter(*effect, "intensity");
    const auto tint = assets::find_particle_parameter(*effect, "tint");
    const auto target = assets::find_particle_parameter(*effect, "target");
    REQUIRE(intensity.has_value());
    REQUIRE(tint.has_value());
    REQUIRE(target.has_value());
    CHECK(effect->parameters[*intensity].kind == assets::particle_parameter_kind::number);
    CHECK(effect->parameters[*intensity].value.x == doctest::Approx(1.5f));
    CHECK(effect->parameters[*tint].kind == assets::particle_parameter_kind::color);
    CHECK(effect->parameters[*tint].value == core::math::vec4{1.0f, 0.5f, 0.25f, 1.0f});
    CHECK(effect->parameters[*target].kind == assets::particle_parameter_kind::vector);
    CHECK(effect->parameters[*target].value.z == doctest::Approx(2.0f));

    REQUIRE(effect->emitters.size() == 1);
    const assets::particle_emitter& emitter = effect->emitters[0];
    CHECK(emitter.name == "flames");
    CHECK(emitter.max_particles == 40000);
    CHECK(emitter.duration == doctest::Approx(2.0f));
    CHECK_FALSE(emitter.looping);
    CHECK(emitter.start_delay == doctest::Approx(0.5f));
    CHECK(emitter.rate == doctest::Approx(12000.0f));
    REQUIRE(emitter.bursts.size() == 1);
    CHECK(emitter.bursts[0] == assets::particle_burst{0.25f, 400, 3, 0.1f});
    CHECK(emitter.shape.type == assets::particle_shape::disc);
    CHECK(emitter.shape.radius == doctest::Approx(0.4f));
    CHECK(emitter.shape.surface);
    CHECK(emitter.shape.spread == doctest::Approx(12.0f));
    CHECK(emitter.shape.radial);
    CHECK(emitter.lifetime == assets::particle_range{0.6f, 1.2f});
    // A single number is a range of one value.
    CHECK(emitter.speed == assets::particle_range{2.0f, 2.0f});
    CHECK(emitter.rotation == assets::particle_range{0.0f, 360.0f});
    CHECK(emitter.angular_velocity == assets::particle_range{-90.0f, 90.0f});
    CHECK(emitter.color_min == core::math::vec4{4.0f, 1.6f, 0.4f, 1.0f});
    CHECK(emitter.color_max == core::math::vec4{5.0f, 2.4f, 0.6f, 0.5f});
    CHECK(emitter.color_over_life.size() == 2);
    CHECK(emitter.size_over_life.size() == 2);
    CHECK(emitter.gravity.z == doctest::Approx(1.5f));
    CHECK(emitter.drag == doctest::Approx(0.8f));
    CHECK(emitter.wind == doctest::Approx(0.4f));
    CHECK(emitter.noise == assets::particle_noise{2.0f, 0.9f, 0.6f});
    REQUIRE(emitter.attractors.size() == 1);
    CHECK(emitter.attractors[0].radius == doctest::Approx(4.0f));
    // A collision block turns collision on unless it says otherwise.
    CHECK(emitter.collision == assets::particle_collision{true, 0.4f, 0.2f, 0.5f});
    CHECK(emitter.collision.mode == assets::particle_collision_mode::depth);
    CHECK(emitter.space == assets::particle_space::local);
    CHECK(emitter.render.mode == assets::particle_render_mode::stretched);
    CHECK(emitter.render.texture == "textures/flame.png");
    CHECK(emitter.render.flipbook == assets::particle_flipbook{4, 2, 12.0f, true, true});
    CHECK(emitter.render.blend == assets::particle_blend::premultiplied);
    CHECK(emitter.render.lit);
    CHECK(emitter.render.softness == doctest::Approx(0.3f));
    CHECK(emitter.render.sort);
    CHECK(emitter.render.stretch == doctest::Approx(0.05f));
    CHECK(emitter.bindings == std::vector<assets::particle_binding>{
                                  {assets::particle_property::rate, *intensity},
                                  {assets::particle_property::color, *tint},
                                  {assets::particle_property::attractor_position, *target},
                              });
    CHECK(emitter.seed == 17);
}

TEST_CASE("particle effect: the keys an emitter leaves out keep their defaults, and an unknown key only warns")
{
    const std::optional<assets::particle_effect> effect =
        assets::parse_particle_effect(R"({"emitters": [{}]})", "plain.particles.json");
    REQUIRE(effect.has_value());
    CHECK(effect->parameters.empty());
    REQUIRE(effect->emitters.size() == 1);
    CHECK(effect->emitters[0] == assets::particle_emitter{});

    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    CHECK(assets::parse_particle_effect(R"({"emitters": [{"colour": [1, 0, 0, 1], "render": {"glow": 2}}], "x": 1})",
                                        "odd.particles.json")
              .has_value());
}

TEST_CASE("particle effect: text that is no effect is refused with the reason")
{
    const char* const broken[] = {
        "not json",
        "[1, 2]",
        "{}",
        R"({"emitters": []})",
        R"({"emitters": [1]})",
        R"({"emitters": [{"max_particles": 0}]})",
        R"({"emitters": [{"max_particles": 2000000}]})",
        R"({"emitters": [{"duration": 0}]})",
        R"({"emitters": [{"rate": -1}]})",
        R"({"emitters": [{"lifetime": [2, 1]}]})",
        R"({"emitters": [{"lifetime": 0}]})",
        R"({"emitters": [{"size": "big"}]})",
        R"({"emitters": [{"color": [1, 0, 0]}]})",
        R"({"emitters": [{"color": [1, 0, 0, 2]}]})",
        R"({"emitters": [{"shape": {"type": "torus"}}]})",
        R"({"emitters": [{"shape": {"spread": 200}}]})",
        R"({"emitters": [{"shape": {"type": "box", "extents": [1, -1, 1]}}]})",
        R"({"emitters": [{"bursts": [{"cycles": 0}]}]})",
        R"({"emitters": [{"color_over_life": [{"time": 0.5, "value": [1, 1, 1, 1]}, {"time": 0.2, "value": [1, 1, 1, 1]}]}]})",
        R"({"emitters": [{"size_over_life": [{"time": 2, "value": 1}]}]})",
        R"({"emitters": [{"forces": {"attractors": [{}, {}, {}, {}, {}]}}]})",
        R"({"emitters": [{"collision": {"bounce": 2}}]})",
        R"({"emitters": [{"collision": {"mode": "mesh"}}]})",
        R"({"emitters": [{"space": "screen"}]})",
        R"({"emitters": [{"render": {"mode": "mesh"}}]})",
        R"({"emitters": [{"render": {"mode": "ribbon", "sort": true}}]})",
        R"({"emitters": [{"render": {"blend": "multiply"}}]})",
        R"({"emitters": [{"render": {"flipbook": {"columns": 0}}}]})",
        R"({"emitters": [{"bindings": {"rate": "missing"}}]})",
        R"({"emitters": [{"bindings": {"wobble": "intensity"}}], "parameters": {"intensity": 1}})",
        R"({"emitters": [{"bindings": {"color": "intensity"}}], "parameters": {"intensity": 1}})",
        R"({"emitters": [{"bindings": {"rate": "tint"}}], "parameters": {"tint": [1, 1, 1, 1]}})",
        R"({"emitters": [{}], "parameters": {"name": "text"}})",
        R"({"emitters": [{}], "parameters": {"pair": [1, 2]}})",
    };
    for (const char* text : broken)
    {
        CAPTURE(text);
        std::string error;
        CHECK_FALSE(assets::parse_particle_effect(text, "broken", &error).has_value());
        CHECK_FALSE(error.empty());
    }

    // The reason names where in the file the bad value is.
    std::string error;
    CHECK_FALSE(
        assets::parse_particle_effect(R"({"emitters": [{}, {"shape": {"radius": -1}}]})", "", &error).has_value());
    CHECK(error.find("emitters[1].shape.radius") != std::string::npos);
}

TEST_CASE("particle effect: an effect holds at most sixteen emitters")
{
    std::string text = R"({"emitters": [{})";
    for (uint32_t i = 1; i < assets::max_particle_emitters; ++i)
    {
        text += ", {}";
    }
    CHECK(assets::parse_particle_effect(text + "]}").has_value());
    CHECK_FALSE(assets::parse_particle_effect(text + ", {}]}").has_value());
}

TEST_CASE("particle effect: every property has a name that reads back as it, and binds to one kind of parameter")
{
    for (uint32_t i = 0; i < assets::particle_property_count; ++i)
    {
        const auto property = static_cast<assets::particle_property>(i);
        CAPTURE(i);
        CHECK(assets::particle_property_from_name(assets::particle_property_name(property)) == property);
    }
    CHECK_FALSE(assets::particle_property_from_name("Rate").has_value());
    CHECK(assets::particle_property_kind(assets::particle_property::size) == assets::particle_parameter_kind::number);
    CHECK(assets::particle_property_kind(assets::particle_property::color) == assets::particle_parameter_kind::color);
    CHECK(assets::particle_property_kind(assets::particle_property::attractor_position) ==
          assets::particle_parameter_kind::vector);
}

TEST_CASE("particle effect: a curve over life is linear between its keys and held past its ends")
{
    const std::vector<assets::particle_scalar_key> size = {{0.25f, 1.0f}, {0.75f, 3.0f}};
    CHECK(assets::sample_particle_curve(size, 0.0f) == doctest::Approx(1.0f));
    CHECK(assets::sample_particle_curve(size, 0.5f) == doctest::Approx(2.0f));
    CHECK(assets::sample_particle_curve(size, 1.0f) == doctest::Approx(3.0f));
    CHECK(assets::sample_particle_curve(size, 7.0f) == doctest::Approx(3.0f));
    CHECK(assets::sample_particle_curve(std::span<const assets::particle_scalar_key>{}, 0.5f) == doctest::Approx(1.0f));

    const std::vector<assets::particle_color_key> fade = {{0.0f, {1.0f, 1.0f, 1.0f, 1.0f}},
                                                          {1.0f, {0.0f, 0.5f, 1.0f, 0.0f}}};
    const core::math::vec4 half = assets::sample_particle_curve(fade, 0.5f);
    CHECK(half.x == doctest::Approx(0.5f));
    CHECK(half.y == doctest::Approx(0.75f));
    CHECK(half.z == doctest::Approx(1.0f));
    CHECK(half.w == doctest::Approx(0.5f));
    CHECK(assets::sample_particle_curve(std::span<const assets::particle_color_key>{}, 0.5f) == core::math::vec4{1.0f});
}

TEST_CASE("particle effect: the asset database claims a .particles.json file for the particle effect importer")
{
    CHECK(assets::importer_for("effects/fire.particles.json") == "particle_effect");
    CHECK(assets::importer_for("effects/FIRE.PARTICLES.JSON") == "particle_effect");
    CHECK(assets::importer_for("effects/fire.json").empty());
    CHECK(assets::default_import_settings("particle_effect").empty());
}

TEST_CASE("particle effect: the cook copies an effect that reads as one and reports one that does not")
{
    tests::temporary_directory source;
    source.write_file("effects/fire.particles.json", fire);
    source.write_file("effects/broken.particles.json", R"({"emitters": [{"rate": "lots"}]})");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"effects/broken.particles.json"});
    CHECK(report.copied == 1);
    CHECK(std::filesystem::exists(output.path() / "effects/fire.particles.json"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "effects/broken.particles.json"));
}

TEST_CASE("particle effect: a collision names what it collides with")
{
    const auto effect = assets::parse_particle_effect(
        R"({"emitters": [{"collision": {"mode": "distance_field", "bounce": 0.5}}, {"collision": {"mode": "depth"}}]})",
        "modes");
    REQUIRE(effect.has_value());
    REQUIRE(effect->emitters.size() == 2);
    CHECK(effect->emitters[0].collision.enabled);
    CHECK(effect->emitters[0].collision.mode == assets::particle_collision_mode::distance_field);
    CHECK(effect->emitters[0].collision.bounce == doctest::Approx(0.5f));
    CHECK(effect->emitters[1].collision.mode == assets::particle_collision_mode::depth);
}
