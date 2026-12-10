// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <core/math/easing.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/ui_animation.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    const char* const animation_file = R"({ "format": "alphaengine.uianim", "version": 1, "animations": [
        { "name": "open", "duration": 1.0,
          "tracks": [
            { "widget": "menu", "property": "opacity",
              "keys": [ { "time": 0, "value": 0 }, { "time": 1, "value": 1, "easing": "in_quad" } ] },
            { "widget": "menu", "property": "background-color",
              "keys": [ { "time": 0, "value": "#000000" }, { "time": 0.5, "value": "#ff0000" } ] },
            { "widget": "menu", "property": "scale", "keys": [ { "time": 0.25, "value": 2 } ] } ],
          "events": [ { "time": 0.5, "name": "half" }, { "time": 0, "name": "start" }, { "time": 1, "name": "end" } ] },
        { "name": "pulse", "loop": true,
          "tracks": [ { "widget": "dot", "property": "translate",
                        "keys": [ { "time": 0, "value": [0, 0] }, { "time": 2, "value": [10, -4] } ] } ],
          "events": [ { "time": 1, "name": "beat" } ] } ] })";

    std::vector<ui::ui_animation> animations()
    {
        std::string error;
        std::optional<std::vector<ui::ui_animation>> parsed = ui::parse_ui_animations(animation_file, error);
        INFO(error);
        REQUIRE(parsed.has_value());
        return std::move(*parsed);
    }

    std::vector<std::string> step(ui::ui_animation_playhead& playhead, float seconds)
    {
        std::vector<std::string> events;
        playhead.advance(seconds, events);
        return events;
    }

    using names = std::vector<std::string>;
} // namespace

TEST_CASE("ui animation: a file is read, written and read back the same, and a malformed one is refused")
{
    const std::vector<ui::ui_animation> read = animations();
    REQUIRE(read.size() == 2);
    CHECK(read[0].name == "open");
    CHECK(read[0].tracks.size() == 3);
    CHECK(read[0].tracks[1].keys[1].value[0] == 255.0f);
    CHECK(read[0].tracks[2].keys[0].value[1] == 2.0f);
    // Events are kept in time order.
    CHECK(read[0].events.front().name == "start");
    // Without a duration, an animation ends at its last key or event.
    CHECK(read[1].duration == 2.0f);
    CHECK(read[1].loop);

    std::string error;
    const std::optional<std::vector<ui::ui_animation>> again =
        ui::parse_ui_animations(ui::serialize_ui_animations(read), error);
    INFO(error);
    REQUIRE(again.has_value());
    CHECK(*again == read);

    // A document carries animations of its own.
    const std::optional<ui::document> doc =
        ui::parse_document(std::string{R"({ "format": "alphaengine.ui", "version": 2, "widgets": [], "animations": )"} +
                               ui::serialize_ui_animation_list(read) + "}",
                           error);
    INFO(error);
    REQUIRE(doc.has_value());
    CHECK(doc->animations == read);
    CHECK(ui::parse_document(ui::serialize_document(*doc), error)->animations == read);

    for (const char* bad : {
             R"([ { "name": "a", "tracks": [ { "widget": "w", "property": "font", "keys": [ { "value": 1 } ] } ] } ])",
             R"([ { "name": "a", "tracks": [ { "widget": "w", "property": "opacity", "keys": [] } ] } ])",
             R"([ { "name": "a", "tracks": [ { "widget": "w", "property": "opacity",
                    "keys": [ { "time": 1, "value": 1 }, { "time": 0.5, "value": 0 } ] } ] } ])",
             R"([ { "name": "a", "duration": 0.5, "events": [ { "time": 1, "name": "late" } ] } ])",
             R"([ { "name": "a" }, { "name": "a" } ])",
             R"([ { "name": "a", "tracks": [ { "widget": "w", "property": "opacity",
                    "keys": [ { "value": 1, "easing": "wobbly" } ] } ] } ])",
         })
    {
        CAPTURE(bad);
        CHECK_FALSE(ui::parse_ui_animation_list(bad, "animations", error).has_value());
        CHECK(error.rfind("animations", 0) == 0);
    }
}

TEST_CASE("ui animation: a track is sampled between its keys along each key's curve")
{
    for (const math::easing curve :
         {math::easing::linear, math::easing::in_quad, math::easing::out_back, math::easing::in_out_expo})
    {
        CAPTURE(math::easing_name(curve));
        ui::ui_animation_track track;
        track.property = "opacity";
        track.keys = {ui::ui_animation_key{0.5f, {2.0f, 0, 0, 0}, math::easing::linear},
                      ui::ui_animation_key{1.5f, {4.0f, 0, 0, 0}, curve}};
        CHECK((*ui::sample_track(track, 0.0f))[0] == 2.0f);
        CHECK((*ui::sample_track(track, 0.5f))[0] == 2.0f);
        for (const float time : {0.75f, 1.0f, 1.25f})
        {
            CHECK((*ui::sample_track(track, time))[0] == doctest::Approx(2.0f + 2.0f * math::ease(curve, time - 0.5f)));
        }
        CHECK((*ui::sample_track(track, 9.0f))[0] == 4.0f);
    }
    CHECK_FALSE(ui::sample_track(ui::ui_animation_track{}, 0.0f).has_value());
}

TEST_CASE("ui animation: a playhead fires each event once per pass, forwards, backwards and looping")
{
    const std::vector<ui::ui_animation> read = animations();
    const ui::ui_animation& open = read[0];

    ui::ui_animation_playhead forwards{open, {}};
    CHECK(step(forwards, 0.25f) == names{"start"});
    CHECK(step(forwards, 0.0f).empty());
    CHECK(step(forwards, 0.25f) == names{"half"});
    CHECK(step(forwards, 0.25f).empty());
    std::vector<std::string> events;
    CHECK(forwards.advance(5.0f, events));
    CHECK(events == names{"end"});
    CHECK_FALSE(forwards.playing());
    CHECK(forwards.time() == 1.0f);
    CHECK(step(forwards, 1.0f).empty());

    ui::ui_play_options reversed;
    reversed.reverse = true;
    ui::ui_animation_playhead backwards{open, reversed};
    CHECK(backwards.time() == 1.0f);
    CHECK(step(backwards, 0.6f) == (names{"end", "half"}));
    CHECK(step(backwards, 1.0f) == names{"start"});
    CHECK_FALSE(backwards.playing());
    CHECK(backwards.time() == 0.0f);

    // A loop fires its event on every pass, however many passes one step covers.
    const ui::ui_animation& pulse = read[1];
    ui::ui_play_options doubled;
    doubled.speed = 2.0f;
    ui::ui_animation_playhead looping{pulse, doubled};
    CHECK(step(looping, 0.25f).empty());
    CHECK(step(looping, 0.5f) == names{"beat"});
    CHECK(step(looping, 2.0f) == (names{"beat", "beat"}));
    CHECK(looping.playing());
    CHECK(looping.time() == doctest::Approx(1.5f));

    // Finishing sends a play to its end with the events it had still to pass; a loop just stops.
    ui::ui_animation_playhead finished{open, {}};
    CHECK(step(finished, 0.1f) == names{"start"});
    events.clear();
    CHECK(finished.finish(events));
    CHECK(events == (names{"half", "end"}));
    CHECK(finished.time() == 1.0f);
    events.clear();
    CHECK_FALSE(looping.finish(events));
    CHECK_FALSE(looping.playing());
    CHECK(events.empty());
}
