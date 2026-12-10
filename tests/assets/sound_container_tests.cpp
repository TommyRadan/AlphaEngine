// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <assets/sound_container.hpp>

namespace
{
    // A container with a node of every type, and every field away from its default.
    const char* const k_full = R"({
        "format": "alphaengine.sound",
        "version": 1,
        "root": {
            "type": "switch", "name": "steps", "switch": "surface", "default": "stone",
            "gain": [0.8, 1.0], "pitch": 1.1, "delay": 0.05, "priority": 200, "concurrency": "footsteps",
            "editor": { "x": 10 },
            "children": [
                { "type": "random", "case": "stone", "avoid_repeat": 2, "shuffle": true, "start_offset": [0, 0.02],
                  "children": [
                    { "type": "clip", "clip": "audio/stone_1.ogg" },
                    { "type": "clip", "clip": "audio/stone_2.ogg", "weight": 2.5 },
                    { "type": "clip", "clip": "audio/stone_3.ogg" } ] },
                { "type": "sequence", "case": "metal", "mode": "chain", "gap": 0.25, "children": [
                    { "type": "clip", "clip": "audio/metal.ogg" },
                    { "type": "clip", "clip": "5d41402abc4b2a76b9719d911017c592" } ] },
                { "type": "blend", "case": "engine", "parameter": "speed", "children": [
                    { "type": "clip", "clip": "audio/idle.ogg", "loop": true, "range": [0, 40], "fade": [0, 20] },
                    { "type": "clip", "clip": "audio/drive.ogg", "loop": true, "range": [20, 100], "fade": [20, 0] } ] }
            ]
        }
    })";
} // namespace

TEST_CASE("sound container: a container round-trips through parse and write")
{
    std::string error;
    const std::optional<assets::sound_container> parsed = assets::parse_sound_container(k_full, "full", error);
    REQUIRE_MESSAGE(parsed.has_value(), error);

    const assets::sound_node& root = parsed->root;
    CHECK(root.type == assets::sound_node_type::switched);
    CHECK(root.switch_name == "surface");
    CHECK(root.default_case == "stone");
    CHECK(root.gain == assets::sound_range{0.8f, 1.0f});
    CHECK(root.pitch == assets::sound_range{1.1f, 1.1f});
    CHECK(root.priority == std::optional<std::uint8_t>{200});
    CHECK(root.concurrency == "footsteps");
    REQUIRE(root.children.size() == 3);
    CHECK(root.children[0].avoid_repeat == 2);
    CHECK(root.children[0].shuffle);
    CHECK(root.children[0].children[1].weight == 2.5f);
    CHECK(root.children[1].mode == assets::sound_sequence_mode::chain);
    CHECK(root.children[1].gap == 0.25f);
    CHECK(root.children[2].children[1].fade == assets::sound_range{20.0f, 0.0f});

    const std::string written = assets::write_sound_container(*parsed);
    const std::optional<assets::sound_container> again = assets::parse_sound_container(written, "written", error);
    REQUIRE_MESSAGE(again.has_value(), error);
    CHECK(*again == *parsed);
    CHECK(assets::write_sound_container(*again) == written);

    CHECK(assets::sound_container_clips(*parsed) == std::vector<std::string>{"audio/stone_1.ogg",
                                                                             "audio/stone_2.ogg",
                                                                             "audio/stone_3.ogg",
                                                                             "audio/metal.ogg",
                                                                             "5d41402abc4b2a76b9719d911017c592",
                                                                             "audio/idle.ogg",
                                                                             "audio/drive.ogg"});
    CHECK(assets::is_sound_container_path("audio/Steps.SOUND.json"));
    CHECK_FALSE(assets::is_sound_container_path("audio/steps.json"));
}

TEST_CASE("sound container: a container that does not read names the node at fault")
{
    const auto fails = [](const std::string& root, const std::string& expected)
    {
        std::string error;
        const std::string text = R"({ "format": "alphaengine.sound", "version": 1, "root": )" + root + " }";
        CHECK_FALSE(assets::parse_sound_container(text, "bad", error).has_value());
        CHECK_MESSAGE(error.find(expected) != std::string::npos, error);
    };
    fails(R"({ "type": "clip" })", "names no clip");
    fails(R"({ "type": "random", "children": [] })", "has no children");
    fails(R"({ "type": "loop", "clip": "a.ogg" })", "'type'");
    fails(R"({ "type": "switch", "children": [ { "type": "clip", "clip": "a.ogg" } ] })", "names no switch");
    fails(R"({ "type": "blend", "children": [ { "type": "clip", "clip": "a.ogg" } ] })", "names no parameter");
    fails(R"({ "type": "random", "children": [ { "type": "clip", "clip": "a.ogg", "gain": [1, 0.5] } ] })",
          "root.children[0]: 'gain'");
    fails(R"({ "type": "clip", "clip": "a.ogg", "volume": 1 })", "'volume' is no field");
    fails(R"({ "type": "sequence", "mode": "loop", "children": [ { "type": "clip", "clip": "a.ogg" } ] })", "'mode'");

    std::string error;
    CHECK_FALSE(
        assets::parse_sound_container(R"({ "format": "alphaengine.sequence", "version": 1 })", "x", error).has_value());
}

TEST_CASE("sound container: a blend's gains follow their ranges and fades at the parameter's values")
{
    std::string error;
    const std::optional<assets::sound_container> parsed = assets::parse_sound_container(k_full, "full", error);
    REQUIRE(parsed.has_value());
    const assets::sound_node& blend = parsed->root.children[2];
    const assets::sound_node& idle = blend.children[0];
    const assets::sound_node& drive = blend.children[1];

    // Idle holds to 20 and fades out by 40; drive fades in from 20 to 40 and holds to 100.
    CHECK(assets::sound_blend_gain(idle, 0.0f) == doctest::Approx(1.0f));
    CHECK(assets::sound_blend_gain(idle, 20.0f) == doctest::Approx(1.0f));
    CHECK(assets::sound_blend_gain(idle, 30.0f) == doctest::Approx(0.5f));
    CHECK(assets::sound_blend_gain(idle, 40.0f) == doctest::Approx(0.0f));
    CHECK(assets::sound_blend_gain(idle, 50.0f) == doctest::Approx(0.0f));
    CHECK(assets::sound_blend_gain(drive, 10.0f) == doctest::Approx(0.0f));
    CHECK(assets::sound_blend_gain(drive, 25.0f) == doctest::Approx(0.25f));
    CHECK(assets::sound_blend_gain(drive, 40.0f) == doctest::Approx(1.0f));
    CHECK(assets::sound_blend_gain(drive, 100.0f) == doctest::Approx(1.0f));
    CHECK(assets::sound_blend_gain(drive, 101.0f) == doctest::Approx(0.0f));
}
