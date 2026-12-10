// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/sequence.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    assets::sequence parsed(const std::string& text)
    {
        std::string error;
        std::optional<assets::sequence> sequence = assets::parse_sequence(text, "test.sequence.json", error);
        INFO(error);
        REQUIRE(sequence.has_value());
        return *sequence;
    }

    std::string refusal(const std::string& text)
    {
        std::string error;
        CHECK_FALSE(assets::parse_sequence(text, "test.sequence.json", error).has_value());
        return error;
    }

    // A sequence of @p tracks, six seconds long.
    std::string with_tracks(const std::string& tracks)
    {
        return R"({ "format": "alphaengine.sequence", "version": 1, "length": 6, "tracks": [ )" + tracks + " ] }";
    }

    bool near(const core::math::vec3& a, const core::math::vec3& b)
    {
        return core::math::length(a - b) < 1e-4f;
    }
} // namespace

TEST_CASE("sequence asset: every track kind reads, its keys in time order")
{
    const assets::sequence sequence = parsed(R"({
        "format": "alphaengine.sequence",
        "version": 1,
        "length": 6.0,
        "editor": { "zoom": 2 },
        "tracks": [
            { "type": "transform", "target": "camera_a", "interpolation": "smooth", "editor": { "open": true }, "keys": [
                { "time": 3.0, "position": [-3, 2, 2], "rotation": [1, 0, 0, 0] },
                { "time": 0.0, "position": [-6, 0, 2], "scale": [1, 1, 1], "editor": {} } ] },
            { "type": "camera", "keys": [ { "time": 0.0, "camera": "camera_a" }, { "time": 3.0, "camera": "camera_b" } ] },
            { "type": "active", "target": "door", "keys": [ { "time": 4.0, "active": false } ] },
            { "type": "animation", "target": "robot", "keys": [ { "time": 1.0, "clip": "walk", "fade": 0.2, "loop": false } ] },
            { "type": "audio", "target": "speaker", "keys": [ { "time": 2.0 } ] },
            { "type": "event", "keys": [ { "time": 5.5, "event": "cutscene_done" } ] }
        ]
    })");
    CHECK(sequence.length == doctest::Approx(6.0f));
    REQUIRE(sequence.tracks.size() == 6);

    const assets::sequence_track& move = sequence.tracks[0];
    CHECK(move.kind == assets::sequence_track_kind::transform);
    CHECK(move.target == "camera_a");
    CHECK(move.smooth);
    REQUIRE(move.keys.size() == 2);
    CHECK(move.keys[0].time == doctest::Approx(0.0f));
    CHECK(move.keys[0].scale.has_value());
    CHECK_FALSE(move.keys[0].rotation.has_value());
    CHECK(move.keys[1].time == doctest::Approx(3.0f));
    CHECK(move.keys[1].rotation.has_value());

    CHECK(sequence.tracks[1].kind == assets::sequence_track_kind::camera);
    CHECK(sequence.tracks[1].target.empty());
    CHECK(sequence.tracks[1].keys[1].name == "camera_b");
    CHECK(sequence.tracks[2].kind == assets::sequence_track_kind::active);
    CHECK_FALSE(sequence.tracks[2].keys[0].flag);
    const assets::sequence_key& clip = sequence.tracks[3].keys[0];
    CHECK(clip.name == "walk");
    CHECK(clip.fade == doctest::Approx(0.2f));
    CHECK_FALSE(clip.flag);
    CHECK(sequence.tracks[4].kind == assets::sequence_track_kind::audio);
    CHECK(sequence.tracks[5].keys[0].name == "cutscene_done");

    CHECK(assets::is_sequence_path("content/intro.SEQUENCE.json"));
    CHECK_FALSE(assets::is_sequence_path("content/intro.json"));
    for (const assets::sequence_track_kind kind : {assets::sequence_track_kind::transform,
                                                   assets::sequence_track_kind::camera,
                                                   assets::sequence_track_kind::active,
                                                   assets::sequence_track_kind::animation,
                                                   assets::sequence_track_kind::audio,
                                                   assets::sequence_track_kind::event,
                                                   assets::sequence_track_kind::dialogue})
    {
        CHECK(assets::parse_sequence_track_kind(assets::sequence_track_kind_name(kind)) == kind);
    }
    CHECK(assets::sequence_track_holds_state(assets::sequence_track_kind::camera));
    CHECK_FALSE(assets::sequence_track_holds_state(assets::sequence_track_kind::event));
}

TEST_CASE("sequence asset: a file that is not a sequence is refused with the reason, naming the track")
{
    CHECK(refusal("not json").find("test.sequence.json: it is not JSON") == 0);
    CHECK(refusal(R"({ "format": "alphaengine.scene", "version": 1, "length": 1, "tracks": [] })").find("its format") !=
          std::string::npos);
    CHECK(refusal(R"({ "format": "alphaengine.sequence", "version": 2, "length": 1, "tracks": [] })").find("version") !=
          std::string::npos);
    CHECK(refusal(R"({ "format": "alphaengine.sequence", "version": 1, "length": 0, "tracks": [] })").find("length") !=
          std::string::npos);
    CHECK(refusal(R"({ "format": "alphaengine.sequence", "version": 1, "length": 1, "tracks": [], "speed": 2 })")
              .find("unknown field 'speed'") != std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "teleport", "target": "a", "keys": [] })"))
              .find("track 1 has the unknown type 'teleport'") != std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "event", "keys": [] }, { "type": "transform", "keys": [] })"))
              .find("track 2 has no target node") != std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "camera", "target": "a", "keys": [] })")).find("takes no target") !=
          std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "active", "target": "a", "interpolation": "smooth", "keys": [] })"))
              .find("only a transform track") != std::string::npos);
    CHECK(refusal(with_tracks(
                      R"({ "type": "transform", "target": "a", "keys": [ { "time": 7, "position": [0, 0, 0] } ] })"))
              .find("outside the sequence's length") != std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "transform", "target": "a", "keys": [ { "time": 1, "clip": "walk" } ] })"))
              .find("the field 'clip', which a transform key does not take") != std::string::npos);
    CHECK(
        refusal(with_tracks(R"({ "type": "transform", "target": "a", "keys": [ { "time": 1, "position": [0, 0] } ] })"))
            .find("position") != std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "camera", "keys": [ { "time": 1 } ] })")).find("track 1") !=
          std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "event", "keys": [ { "time": "soon", "event": "a" } ] })"))
              .find("a key has no time") != std::string::npos);
}

TEST_CASE("sequence asset: a transform track interpolates each channel between the keys holding it")
{
    const assets::sequence sequence = parsed(with_tracks(R"(
        { "type": "transform", "target": "a", "keys": [
            { "time": 1, "position": [0, 0, 0], "rotation": [1, 0, 0, 0] },
            { "time": 2, "scale": [2, 2, 2] },
            { "time": 3, "position": [4, 0, 2], "rotation": [0, 0, 0, 1] } ] },
        { "type": "transform", "target": "b", "interpolation": "smooth", "keys": [
            { "time": 0, "position": [0, 0, 0] }, { "time": 4, "position": [8, 0, 0] } ] })"));
    const assets::sequence_track& linear = sequence.tracks[0];

    // Before the first key and after the last, the nearest key's value.
    CHECK(near(*assets::sample_sequence_transform(linear, 0.0f).position, {0, 0, 0}));
    CHECK(near(*assets::sample_sequence_transform(linear, 6.0f).position, {4, 0, 2}));
    // Between, linearly, skipping the key that does not hold the channel.
    const assets::sequence_transform middle = assets::sample_sequence_transform(linear, 2.0f);
    CHECK(near(*middle.position, {2, 0, 1}));
    CHECK(near(*middle.scale, {2, 2, 2}));
    // A rotation half way from none to half a turn about z is a quarter turn.
    const core::math::vec3 turned = *middle.rotation * core::math::vec3{1, 0, 0};
    CHECK(near(turned, {0, 1, 0}));
    // A channel only one key holds is that key's everywhere.
    CHECK(near(*assets::sample_sequence_transform(linear, 0.5f).scale, {2, 2, 2}));

    // Eased: slower than linear early on, the same half way.
    const assets::sequence_track& smooth = sequence.tracks[1];
    CHECK(assets::sample_sequence_transform(smooth, 1.0f).position->x < 2.0f - 0.1f);
    CHECK(near(*assets::sample_sequence_transform(smooth, 2.0f).position, {4, 0, 0}));
    CHECK_FALSE(assets::sample_sequence_transform(smooth, 2.0f).rotation.has_value());
}

TEST_CASE("sequence asset: a trigger track's keys are found by the time passing them")
{
    const assets::sequence sequence = parsed(with_tracks(R"(
        { "type": "event", "keys": [ { "time": 0, "event": "start" }, { "time": 2, "event": "middle" },
                                     { "time": 2, "event": "also" }, { "time": 6, "event": "end" } ] })"));
    const assets::sequence_track& track = sequence.tracks[0];
    const auto names = [&track](float from, float to)
    {
        std::vector<std::string> found;
        for (const assets::sequence_key* key : assets::sequence_keys_between(track, from, to))
        {
            found.push_back(key->name);
        }
        return found;
    };
    CHECK(names(-1.0f, 0.0f) == std::vector<std::string>{"start"});
    CHECK(names(0.0f, 1.0f).empty());
    CHECK(names(1.0f, 2.0f) == std::vector<std::string>{"middle", "also"});
    CHECK(names(2.0f, 6.0f) == std::vector<std::string>{"end"});
    CHECK(names(-1.0f, 6.0f).size() == 4);

    CHECK(assets::sequence_key_at(track, -0.5f) == nullptr);
    CHECK(assets::sequence_key_at(track, 3.0f)->name == "also");
    CHECK(assets::sequence_key_at(track, 6.0f)->name == "end");
}

TEST_CASE("sequence asset: the asset database lists a sequence under its own importer")
{
    const tests::temporary_directory directory;
    directory.write_file("cutscenes/intro.sequence.json", with_tracks(""));
    assets::asset_database database{directory.path()};
    database.scan();
    const assets::asset_record* record = database.find("cutscenes/intro.sequence.json");
    REQUIRE(record != nullptr);
    CHECK(record->importer == "sequence");
}

TEST_CASE("sequence asset: a dialogue track says its keys' lines, from its target when it names one")
{
    const assets::sequence sequence = parsed(with_tracks(R"(
        { "type": "dialogue", "target": "guard", "keys": [ { "time": 1.0, "line": "guard_hello" } ] },
        { "type": "dialogue", "keys": [ { "time": 2.0, "line": "narrator_intro" } ] })"));
    REQUIRE(sequence.tracks.size() == 2);
    CHECK(sequence.tracks[0].kind == assets::sequence_track_kind::dialogue);
    CHECK(sequence.tracks[0].target == "guard");
    CHECK(sequence.tracks[0].keys[0].name == "guard_hello");
    CHECK(sequence.tracks[1].target.empty());
    CHECK_FALSE(assets::sequence_track_holds_state(assets::sequence_track_kind::dialogue));
    CHECK(refusal(with_tracks(R"({ "type": "dialogue", "keys": [ { "time": 1 } ] })")).find("a key has no line") !=
          std::string::npos);
    CHECK(refusal(with_tracks(R"({ "type": "dialogue", "keys": [ { "time": 1, "line": "a", "clip": "b" } ] })"))
              .find("the field 'clip'") != std::string::npos);
}
