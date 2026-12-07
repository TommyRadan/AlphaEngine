// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/model_animation.hpp>
#include <core/os/os.hpp>

namespace
{
    std::optional<assets::model_animation_settings> read(std::string_view text, std::string& error)
    {
        return assets::read_model_animation_settings(nlohmann::json::parse(text), error);
    }

    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
} // namespace

TEST_CASE("model animation: a meta lists each animation's events, with a time, a name and optional data")
{
    std::string error;
    const std::optional<assets::model_animation_settings> settings = read(R"({
        "scale": 1.0,
        "animation": { "events": {
            "walk": [ { "time": 0.4, "name": "footstep", "data": "right" },
                      { "time": 0, "name": "footstep", "data": "left" } ],
            "attack": [ { "time": 0.25, "name": "hit" } ] } }
    })",
                                                                          error);
    INFO(error);
    REQUIRE(settings.has_value());
    REQUIRE(settings->events.size() == 2);
    const std::vector<assets::gltf_animation_event>& walk = settings->events.find("walk")->second;
    REQUIRE(walk.size() == 2);
    CHECK(walk[0].time == doctest::Approx(0.4f));
    CHECK(walk[0].name == "footstep");
    CHECK(walk[0].data == "right");
    const std::vector<assets::gltf_animation_event>& attack = settings->events.find("attack")->second;
    REQUIRE(attack.size() == 1);
    CHECK(attack[0].data.empty());

    // A meta without an animation object asks for nothing.
    const std::optional<assets::model_animation_settings> none = read(R"({ "scale": 1.0 })", error);
    REQUIRE(none.has_value());
    CHECK(none->events.empty());
}

TEST_CASE("model animation: malformed events are refused and the error says why")
{
    const std::vector<std::string_view> malformed = {
        R"({ "animation": 3 })",
        R"({ "animation": { "events": [] } })",
        R"({ "animation": { "events": { "walk": { "time": 0 } } } })",
        R"({ "animation": { "events": { "walk": [ { "time": 0 } ] } } })",
        R"({ "animation": { "events": { "walk": [ { "name": "", "time": 0 } ] } } })",
        R"({ "animation": { "events": { "walk": [ { "name": "step" } ] } } })",
        R"({ "animation": { "events": { "walk": [ { "name": "step", "time": -0.5 } ] } } })",
        R"({ "animation": { "events": { "walk": [ { "name": "step", "time": 0, "data": 2 } ] } } })",
    };
    for (const std::string_view text : malformed)
    {
        CAPTURE(text);
        std::string error;
        CHECK_FALSE(read(text, error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("model animation: a document's animations take their events by name, sorted by time")
{
    assets::gltf_document document;
    document.animations.push_back(assets::gltf_animation{"walk", {}});
    document.animations.push_back(assets::gltf_animation{"idle", {}});
    std::string error;
    const std::optional<assets::model_animation_settings> settings = read(R"({ "animation": { "events": {
        "walk": [ { "time": 0.4, "name": "footstep", "data": "right" },
                  { "time": 0, "name": "footstep", "data": "left" } ],
        "swim": [ { "time": 0, "name": "stroke" } ] } } })",
                                                                          error);
    REQUIRE(settings.has_value());
    const std::vector<std::string> unmatched = assets::apply_animation_events(document, *settings);
    CHECK(unmatched == std::vector<std::string>{"swim"});
    REQUIRE(document.animations[0].events.size() == 2);
    CHECK(document.animations[0].events[0].data == "left");
    CHECK(document.animations[0].events[1].data == "right");
    CHECK(document.animations[1].events.empty());
}

TEST_CASE("model animation: a cooked model carries its animations' events")
{
    assets::gltf_document source;
    source.identity = "models/walker.glb";
    source.nodes.resize(1);
    source.nodes[0].name = "hips";
    source.root_nodes = {0};
    assets::gltf_animation walk;
    walk.name = "walk";
    assets::gltf_node_track track;
    track.node = 0;
    track.translation.keys = {{.time = 0.0f, .value = core::math::vec3{0.0f, 0.0f, 0.0f}},
                              {.time = 0.8f, .value = core::math::vec3{1.2f, 0.0f, 0.0f}}};
    walk.tracks.push_back(track);
    walk.events = {{0.0f, "footstep", "left"}, {0.4f, "footstep", "right"}, {0.6f, "wave", ""}};
    source.animations.push_back(walk);

    const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    const assets::gltf_document cooked = assets::read_cooked_model(
        as_text(bytes), "models/walker.glb", [](const std::string&) { return std::optional<assets::image>{}; });
    REQUIRE(cooked.animations.size() == 1);
    const std::vector<assets::gltf_animation_event>& events = cooked.animations[0].events;
    REQUIRE(events.size() == 3);
    CHECK(events[0].time == 0.0f);
    CHECK(events[0].name == "footstep");
    CHECK(events[0].data == "left");
    CHECK(events[1].time == 0.4f);
    CHECK(events[1].data == "right");
    CHECK(events[2].name == "wave");
    CHECK(events[2].data.empty());
}
