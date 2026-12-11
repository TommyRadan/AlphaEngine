// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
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

TEST_CASE("model animation: the humanoid rig's bones have names, and the hips and legs are what retargeting needs")
{
    for (std::size_t b = 0; b < assets::humanoid_bone_count; ++b)
    {
        const auto bone = static_cast<assets::humanoid_bone>(b);
        CAPTURE(assets::humanoid_bone_name(bone));
        CHECK_FALSE(assets::humanoid_bone_name(bone).empty());
        CHECK(assets::find_humanoid_bone(assets::humanoid_bone_name(bone)) == bone);
    }
    CHECK_FALSE(assets::find_humanoid_bone("tail").has_value());
    CHECK(assets::humanoid_bone_required(assets::humanoid_bone::hips));
    CHECK(assets::humanoid_bone_required(assets::humanoid_bone::right_lower_leg));
    CHECK_FALSE(assets::humanoid_bone_required(assets::humanoid_bone::head));

    assets::humanoid_map map;
    CHECK(map.empty());
    CHECK(map.missing_required() == assets::humanoid_bone::hips);
    for (const assets::humanoid_bone bone : {assets::humanoid_bone::hips,
                                             assets::humanoid_bone::left_upper_leg,
                                             assets::humanoid_bone::left_lower_leg,
                                             assets::humanoid_bone::left_foot,
                                             assets::humanoid_bone::right_upper_leg,
                                             assets::humanoid_bone::right_lower_leg})
    {
        map[bone] = 1;
    }
    CHECK_FALSE(map.empty());
    CHECK(map.missing_required() == assets::humanoid_bone::right_foot);
    map[assets::humanoid_bone::right_foot] = 2;
    CHECK_FALSE(map.missing_required().has_value());
}

TEST_CASE("model animation: a meta maps humanoid bones to its nodes, which a document resolves by name")
{
    std::string error;
    const std::optional<assets::model_animation_settings> settings = read(R"({ "animation": { "humanoid": {
        "left_foot": "ankle.L", "hips": "pelvis", "head": "skull" } } })",
                                                                          error);
    REQUIRE(settings.has_value());
    REQUIRE(settings->humanoid.size() == 3);
    CHECK(settings->humanoid[0].first == assets::humanoid_bone::hips);
    CHECK(settings->humanoid[0].second == "pelvis");
    CHECK(settings->humanoid[2].first == assets::humanoid_bone::left_foot);

    assets::gltf_document document;
    for (const char* name : {"armature", "pelvis", "ankle.L"})
    {
        assets::gltf_node node;
        node.name = name;
        document.nodes.push_back(node);
    }
    const std::vector<std::string> unmatched = assets::apply_humanoid_rig(document, *settings);
    CHECK(unmatched == std::vector<std::string>{"skull"});
    CHECK(document.humanoid[assets::humanoid_bone::hips] == 1);
    CHECK(document.humanoid[assets::humanoid_bone::left_foot] == 2);
    CHECK(document.humanoid[assets::humanoid_bone::head] == assets::humanoid_map::npos);

    // A meta that maps no bone leaves the document's rig alone.
    const std::optional<assets::model_animation_settings> none = read(R"({ "animation": { } })", error);
    REQUIRE(none.has_value());
    CHECK(assets::apply_humanoid_rig(document, *none).empty());
    CHECK(document.humanoid[assets::humanoid_bone::hips] == 1);
}

TEST_CASE("model animation: a malformed humanoid map is refused and the error says why")
{
    const std::vector<std::string_view> malformed = {
        R"({ "animation": { "humanoid": [] } })",
        R"({ "animation": { "humanoid": { "tail": "tail" } } })",
        R"({ "animation": { "humanoid": { "hips": 3 } } })",
        R"({ "animation": { "humanoid": { "hips": "" } } })",
        R"({ "animation": { "humanoid": { "hips": "pelvis", "spine": "pelvis" } } })",
    };
    for (const std::string_view text : malformed)
    {
        CAPTURE(text);
        std::string error;
        CHECK_FALSE(read(text, error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("model animation: a cooked model carries its humanoid rig, and an earlier version has none")
{
    assets::gltf_document source;
    source.identity = "models/walker.glb";
    for (const char* name : {"pelvis", "thigh.L", "shin.L"})
    {
        assets::gltf_node node;
        node.name = name;
        source.nodes.push_back(node);
    }
    source.root_nodes = {0};
    source.humanoid[assets::humanoid_bone::hips] = 0;
    source.humanoid[assets::humanoid_bone::left_lower_leg] = 2;

    const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    const auto no_image = [](const std::string&) { return std::optional<assets::image>{}; };
    const assets::gltf_document cooked = assets::read_cooked_model(as_text(bytes), "models/walker.glb", no_image);
    CHECK(cooked.humanoid == source.humanoid);

    // Version 9 ends where the rig would start (without the face rig's
    // absent byte, the strands' empty count and each node's strands after
    // it), and reads as a model with none.
    assets::gltf_document plain = source;
    plain.humanoid = assets::humanoid_map{};
    std::vector<std::byte> version_9 = assets::write_cooked_model(plain, core::os::utf8_path("/content"));
    version_9.resize(version_9.size() - sizeof(uint32_t) - 1 - sizeof(uint32_t) - 3 * sizeof(uint64_t));
    const uint32_t nine = 9;
    std::memcpy(version_9.data() + 8, &nine, sizeof(nine));
    const assets::gltf_document earlier = assets::read_cooked_model(as_text(version_9), "models/walker.glb", no_image);
    CHECK(earlier.humanoid.empty());
    CHECK(earlier.nodes.size() == 3);

    // A rig naming a node the model does not have is refused.
    assets::gltf_document broken = source;
    broken.humanoid[assets::humanoid_bone::head] = 7;
    const std::vector<std::byte> broken_bytes = assets::write_cooked_model(broken, core::os::utf8_path("/content"));
    CHECK_THROWS(assets::read_cooked_model(as_text(broken_bytes), "models/walker.glb", no_image));
}
