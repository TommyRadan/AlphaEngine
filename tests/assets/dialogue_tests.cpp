// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <assets/dialogue.hpp>

namespace
{
    std::optional<assets::dialogue> parse(const std::string& text, std::string& error)
    {
        return assets::parse_dialogue(text, "test.dialogue.json", error);
    }
} // namespace

TEST_CASE("dialogue: a file reads into its lines, each with the file's audio pattern unless it names its own")
{
    std::string error;
    const std::optional<assets::dialogue> dialogue = parse(R"({
        "format": "alphaengine.dialogue",
        "version": 1,
        "audio": "audio/dialogue/{locale}/{id}.ogg",
        "lines": [
            { "id": "hello", "speaker": "speaker.guard", "text_key": "line.hello" },
            { "id": "alarm", "text_key": "line.alarm", "priority": 200, "channel": "barks",
              "audio": "audio/barks/{id}.ogg", "editor": { "note": "loud" } },
            { "id": "thought", "text_key": "line.thought", "audio": null, "duration": 2.5,
              "priority": 10, "droppable": true }
        ]
    })",
                                                           error);
    REQUIRE_MESSAGE(dialogue.has_value(), error);
    REQUIRE(dialogue->lines.size() == 3);

    const assets::dialogue_line* hello = dialogue->find("hello");
    REQUIRE(hello != nullptr);
    CHECK(hello->speaker == "speaker.guard");
    CHECK(hello->text_key == "line.hello");
    CHECK(hello->audio == "audio/dialogue/{locale}/{id}.ogg");
    CHECK(hello->channel == "main");
    CHECK(hello->priority == 128);
    CHECK_FALSE(hello->droppable);
    CHECK_FALSE(hello->duration.has_value());

    const assets::dialogue_line* alarm = dialogue->find("alarm");
    REQUIRE(alarm != nullptr);
    CHECK(alarm->priority == 200);
    CHECK(alarm->channel == "barks");
    CHECK(alarm->audio == "audio/barks/{id}.ogg");

    const assets::dialogue_line* thought = dialogue->find("thought");
    REQUIRE(thought != nullptr);
    CHECK(thought->audio.empty());
    CHECK(thought->droppable);
    REQUIRE(thought->duration.has_value());
    CHECK(*thought->duration == doctest::Approx(2.5f));
    CHECK(dialogue->find("missing") == nullptr);
}

TEST_CASE("dialogue: a file that is not dialogue names what is wrong")
{
    const auto fails = [](const std::string& lines, const std::string& expected)
    {
        std::string error;
        CHECK_FALSE(parse(R"({ "format": "alphaengine.dialogue", "version": 1, "lines": [)" + lines + "] }", error)
                        .has_value());
        CHECK_MESSAGE(error.find(expected) != std::string::npos, error);
    };
    fails(R"({ "text_key": "a" })", "no id");
    fails(R"({ "id": "a" })", "text_key");
    fails(R"({ "id": "a", "text_key": "a" }, { "id": "a", "text_key": "b" })", "two lines");
    fails(R"({ "id": "a", "text_key": "a", "priority": 300 })", "priority");
    fails(R"({ "id": "a", "text_key": "a", "duration": -1 })", "duration");
    fails(R"({ "id": "a", "text_key": "a", "droppable": "yes" })", "droppable");
    std::string error;
    CHECK_FALSE(parse(R"({ "format": "alphaengine.music", "version": 1 })", error).has_value());
    CHECK(error.find("format") != std::string::npos);
}

TEST_CASE("dialogue: a line's audio is looked for in the locale, the locales it falls back to, then the default's")
{
    const std::vector<std::string> candidates =
        assets::dialogue_audio_candidates("audio/dialogue/{locale}/{id}.ogg", "hello", "de-AT", "en-us");
    CHECK(candidates == std::vector<std::string>{"audio/dialogue/de-at/hello.ogg",
                                                 "audio/dialogue/de/hello.ogg",
                                                 "audio/dialogue/en-us/hello.ogg",
                                                 "audio/dialogue/en/hello.ogg"});
    // The default's chain adds only what the locale's did not.
    CHECK(assets::dialogue_audio_candidates("{locale}/{id}.ogg", "a", "en-gb", "en") ==
          std::vector<std::string>{"en-gb/a.ogg", "en/a.ogg"});
    // A pattern without a locale names one file; no pattern names none.
    CHECK(assets::dialogue_audio_candidates("vo/{id}.ogg", "a", "de", "en") == std::vector<std::string>{"vo/a.ogg"});
    CHECK(assets::dialogue_audio_candidates("", "a", "de", "en").empty());
}

TEST_CASE("dialogue: a silent line lasts by its text's length, in codepoints, and at least a second and a half")
{
    CHECK(assets::dialogue_text_seconds("") == doctest::Approx(1.5));
    CHECK(assets::dialogue_text_seconds(std::string(30, 'a')) == doctest::Approx(2.5));
    // Thirty codepoints of two bytes each last as long as thirty of one.
    std::string umlauts;
    for (int i = 0; i < 30; ++i)
    {
        umlauts += "\xc3\xbc";
    }
    CHECK(assets::dialogue_text_seconds(umlauts) == doctest::Approx(2.5));
    CHECK(assets::is_dialogue_path("audio/Guard.DIALOGUE.json"));
    CHECK_FALSE(assets::is_dialogue_path("audio/guard.music.json"));
}
