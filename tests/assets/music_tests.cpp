// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <assets/music.hpp>

namespace
{
    // Music with every field away from its default.
    const char* const k_full = R"({
        "format": "alphaengine.music",
        "version": 1,
        "tempo": 96,
        "beats_per_bar": 3,
        "segments": [
            { "name": "explore", "bars": 4, "stems": [
                { "clip": "music/pad.ogg" },
                { "clip": "music/drums.ogg", "gain": 0.5, "parameter": "intensity", "range": [0.3, 0.8], "fade": [0.1, 0.2] }
            ] },
            { "name": "riser", "bars": 1, "entry": 1, "stems": [ { "clip": "music/riser.ogg" } ] },
            { "name": "combat", "bars": 2, "stems": [ { "clip": "music/combat.ogg" }, { "clip": "music/pad.ogg" } ] }
        ],
        "states": [
            { "name": "explore", "segments": ["explore"] },
            { "name": "combat", "segments": ["combat", "explore"] }
        ],
        "transitions": [
            { "from": "explore", "to": "combat", "at": "beat", "fade_out": 0.5, "segment": "riser" },
            { "from": "*", "to": "explore", "at": "end", "fade_in": 1.0 }
        ],
        "stingers": [ { "name": "hit", "clip": "music/hit.ogg", "at": "bar", "gain": 0.7 } ],
        "editor": { "anything": true }
    })";

    std::optional<assets::music> parse(const std::string& text, std::string& error)
    {
        return assets::parse_music(text, "test.music.json", error);
    }
} // namespace

TEST_CASE("music: a file reads into its tempo, segments, states, transitions and stingers")
{
    std::string error;
    const std::optional<assets::music> music = parse(k_full, error);
    REQUIRE_MESSAGE(music.has_value(), error);
    CHECK(music->tempo == 96.0);
    CHECK(music->beats_per_bar == 3);
    REQUIRE(music->segments.size() == 3);
    CHECK(music->segments[0].bars == 4);
    REQUIRE(music->segments[0].stems.size() == 2);
    const assets::music_stem& drums = music->segments[0].stems[1];
    CHECK(drums.gain == doctest::Approx(0.5f));
    CHECK(drums.parameter == "intensity");
    CHECK(drums.range_min == doctest::Approx(0.3f));
    CHECK(drums.range_max == doctest::Approx(0.8f));
    CHECK(drums.fade_in == doctest::Approx(0.1f));
    CHECK(drums.fade_out == doctest::Approx(0.2f));
    CHECK(music->segments[1].entry_beats == doctest::Approx(1.0f));

    const assets::music_state* combat = music->find_state("combat");
    REQUIRE(combat != nullptr);
    CHECK(combat->segments == std::vector<std::size_t>{2, 0});
    CHECK(music->find_state("menu") == nullptr);

    const assets::music_transition* to_combat = music->find_transition("explore", "combat");
    REQUIRE(to_combat != nullptr);
    CHECK(to_combat->at == assets::music_boundary::beat);
    CHECK(to_combat->fade_out == doctest::Approx(0.5f));
    CHECK(to_combat->segment == std::optional<std::size_t>{1});
    // The transition from any state answers for a pair no transition names.
    const assets::music_transition* to_explore = music->find_transition("combat", "explore");
    REQUIRE(to_explore != nullptr);
    CHECK(to_explore->from.empty());
    CHECK(to_explore->at == assets::music_boundary::end);
    CHECK(to_explore->fade_in == doctest::Approx(1.0f));
    CHECK(music->find_transition("explore", "menu") == nullptr);

    const assets::music_stinger* hit = music->find_stinger("hit");
    REQUIRE(hit != nullptr);
    CHECK(hit->at == assets::music_boundary::bar);
    CHECK(hit->gain == doctest::Approx(0.7f));

    // Every clip once, the stinger's among them.
    const std::vector<std::string> clips = music->clips();
    CHECK(clips.size() == 5);
}

TEST_CASE("music: a file that is not music names what is wrong")
{
    const auto fails = [](const std::string& text, const std::string& expected)
    {
        std::string error;
        CHECK_FALSE(parse(text, error).has_value());
        CHECK_MESSAGE(error.find(expected) != std::string::npos, error);
    };
    const std::string segments = R"("segments": [ { "name": "a", "bars": 1, "stems": [ { "clip": "a.ogg" } ] } ])";
    fails(R"({ "format": "alphaengine.music", "version": 1, "tempo": 0, )" + segments +
              R"(, "states": [ { "name": "s", "segments": ["a"] } ] })",
          "tempo");
    fails(R"({ "format": "alphaengine.music", "version": 1, )" + segments +
              R"(, "states": [ { "name": "s", "segments": ["b"] } ] })",
          "b");
    fails(R"({ "format": "alphaengine.music", "version": 1, )" + segments +
              R"(, "states": [ { "name": "s", "segments": ["a"] } ], "transitions": [ { "to": "t" } ] })",
          "t");
    fails(R"({ "format": "alphaengine.music", "version": 1, )" + segments +
              R"(, "states": [ { "name": "s", "segments": ["a"] } ],
                 "stingers": [ { "name": "x", "clip": "x.ogg", "at": "soon" } ] })",
          "soon");
    fails(
        R"({ "format": "alphaengine.music", "version": 1, "segments": [ { "name": "a", "bars": 0, "stems": [ { "clip": "a.ogg" } ] } ],
               "states": [ { "name": "s", "segments": ["a"] } ] })",
        "bars");
    fails(R"({ "format": "alphaengine.sound", "version": 1 })", "format");
}

TEST_CASE("music: a stem's gain follows its parameter within its range and fades at its ends")
{
    assets::music_stem always;
    CHECK(assets::music_stem_gain(always, -5.0f) == 1.0f);

    assets::music_stem stem;
    stem.parameter = "intensity";
    stem.range_min = 0.2f;
    stem.range_max = 0.8f;
    stem.fade_in = 0.2f;
    stem.fade_out = 0.1f;
    CHECK(assets::music_stem_gain(stem, 0.1f) == 0.0f);
    CHECK(assets::music_stem_gain(stem, 0.3f) == doctest::Approx(0.5f));
    CHECK(assets::music_stem_gain(stem, 0.5f) == 1.0f);
    CHECK(assets::music_stem_gain(stem, 0.75f) == doctest::Approx(0.5f));
    CHECK(assets::music_stem_gain(stem, 0.9f) == 0.0f);
}

TEST_CASE("music: the next boundary lands on the grid of beats and bars from the origin")
{
    const double beat = assets::music_beat_frames(240.0, 48000);
    CHECK(beat == doctest::Approx(12000.0));
    // A grid whose first downbeat is frame 1000.
    CHECK(assets::next_music_boundary(1000, beat, 4, 1000, assets::music_boundary::bar) == 1000);
    CHECK(assets::next_music_boundary(1000, beat, 4, 1001, assets::music_boundary::bar) == 49000);
    CHECK(assets::next_music_boundary(1000, beat, 4, 21000, assets::music_boundary::beat) == 25000);
    CHECK(assets::next_music_boundary(1000, beat, 4, 25000, assets::music_boundary::beat) == 25000);
    CHECK(assets::next_music_boundary(1000, beat, 4, 21000, assets::music_boundary::now) == 21000);
    // Before the origin, nothing is on the grid yet: the earliest frame stands.
    CHECK(assets::next_music_boundary(1000, beat, 4, 500, assets::music_boundary::bar) == 1000);

    // A tempo whose beat is not a whole number of frames keeps to the grid over many bars.
    const double odd = assets::music_beat_frames(97.0, 48000);
    const std::uint64_t far = assets::next_music_boundary(0, odd, 4, 10'000'000, assets::music_boundary::bar);
    const double bars = static_cast<double>(far) / (odd * 4.0);
    CHECK(std::abs(static_cast<double>(far) - std::round(bars) * odd * 4.0) <= 0.5);
    CHECK(static_cast<double>(far) - 10'000'000.0 < odd * 4.0);
}

TEST_CASE("music: a music file is recognised by its ending in any case")
{
    CHECK(assets::is_music_path("audio/theme.music.json"));
    CHECK(assets::is_music_path("AUDIO/THEME.MUSIC.JSON"));
    CHECK_FALSE(assets::is_music_path("audio/theme.sound.json"));
    CHECK(assets::music_boundary_name(assets::music_boundary::end) == "end");
}
