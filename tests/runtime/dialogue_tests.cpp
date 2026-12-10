// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <assets/dialogue.hpp>
#include <assets/string_table.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/event_engine.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/localization.hpp>

namespace
{
    assets::dialogue dialogue_of(const std::string& text)
    {
        std::string error;
        std::optional<assets::dialogue> parsed = assets::parse_dialogue(text, "test.dialogue.json", error);
        REQUIRE_MESSAGE(parsed.has_value(), error);
        return *parsed;
    }

    // Silent lines of one second, of a low, the default and a high priority, and a low one that may be dropped.
    const char* const k_silent = R"({
        "format": "alphaengine.dialogue", "version": 1,
        "lines": [
            { "id": "first", "text_key": "first", "audio": null, "duration": 1.0 },
            { "id": "second", "text_key": "second", "audio": null, "duration": 1.0 },
            { "id": "bark", "text_key": "bark", "audio": null, "duration": 1.0, "priority": 200 },
            { "id": "aside", "text_key": "aside", "audio": null, "duration": 1.0, "priority": 50 },
            { "id": "mutter", "text_key": "mutter", "audio": null, "duration": 1.0, "priority": 50, "droppable": true },
            { "id": "long", "text_key": "long", "audio": null }
        ]
    })";

    // Every dialogue event, in the order the bus carried them, as "<kind> <line>".
    struct event_log
    {
        explicit event_log(core::event_bus& events)
            : started{events.subscribe<runtime::dialogue_line_started>(
                  [this](const runtime::dialogue_line_started& event)
                  {
                      entries.push_back((event.relocalized ? "relocalized " : "started ") + event.line);
                      last_started = event;
                  })},
              finished{
                  events.subscribe<runtime::dialogue_line_finished>([this](const runtime::dialogue_line_finished& event)
                                                                    { entries.push_back("finished " + event.line); })},
              interrupted{events.subscribe<runtime::dialogue_line_interrupted>(
                  [this](const runtime::dialogue_line_interrupted& event)
                  { entries.push_back("interrupted " + event.line + " by " + event.by); })}
        {
        }

        std::vector<std::string> entries;
        runtime::dialogue_line_started last_started;
        core::subscription started;
        core::subscription finished;
        core::subscription interrupted;
    };

    // A clip of @p seconds at 48 kHz holding a quiet constant.
    std::shared_ptr<core::audio_clip> clip_of(double seconds)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = static_cast<std::uint32_t>(seconds * 48000.0);
        clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * core::audio::k_mixer_channels, 0.1f);
        return clip;
    }

    assets::string_table table_of(const std::string& locale, std::map<std::string, std::string> strings)
    {
        return assets::string_table{locale, std::move(strings)};
    }
} // namespace

TEST_CASE("dialogue system: a higher priority interrupts, an equal one queues and a droppable lower one is dropped")
{
    core::event_bus events;
    events.init();
    event_log log{events};
    runtime::dialogue_system dialogue{nullptr, &events, nullptr};
    dialogue.add(dialogue_of(k_silent), "test");

    CHECK(dialogue.say("first") != 0);
    CHECK(dialogue.current("main") == "first");
    const std::uint64_t second = dialogue.say("second");
    CHECK(second != 0);
    CHECK(dialogue.queued("main") == 1);
    // A lower one that may be dropped is; one that may not waits behind the equal one.
    CHECK(dialogue.say("mutter") == 0);
    CHECK(dialogue.say("aside") != 0);
    CHECK(dialogue.queued("main") == 2);
    // A higher one cuts the playing line short and starts at once.
    dialogue.update(0.5);
    CHECK(dialogue.say("bark", {.channel = "main"}) != 0);
    CHECK(dialogue.current("main") == "bark");
    CHECK(dialogue.say("missing") == 0);

    // The bark plays its second, then the equal line, then the lower one.
    for (int i = 0; i < 40; ++i)
    {
        dialogue.update(0.1);
    }
    CHECK(dialogue.current("main").empty());
    CHECK(log.entries == std::vector<std::string>{"started first",
                                                  "interrupted first by bark",
                                                  "started bark",
                                                  "finished bark",
                                                  "started second",
                                                  "finished second",
                                                  "started aside",
                                                  "finished aside"});

    // Channels play apart; a stop interrupts the line and drops the queue.
    log.entries.clear();
    dialogue.say("first");
    dialogue.say("second");
    dialogue.say("bark", {.channel = "barks"});
    CHECK(dialogue.current("barks") == "bark");
    CHECK(dialogue.current("main") == "first");
    dialogue.stop("main");
    CHECK(dialogue.current("main").empty());
    CHECK(dialogue.queued("main") == 0);
    CHECK(log.entries ==
          std::vector<std::string>{"started first", "started bark", "interrupted first by ", "interrupted second by "});
    events.quit();
}

TEST_CASE("dialogue system: a line without audio ends after the time its text gives")
{
    core::event_bus events;
    events.init();
    event_log log{events};
    runtime::localization strings;
    strings.add_table(table_of("en", {{"long", std::string(30, 'a')}}));
    runtime::dialogue_system dialogue{nullptr, &events, &strings};
    dialogue.add(dialogue_of(k_silent), "test");
    dialogue.say("long");
    CHECK(log.last_started.duration == doctest::Approx(2.5));
    for (int i = 0; i < 24; ++i)
    {
        dialogue.update(0.1);
    }
    CHECK(dialogue.current("main") == "long");
    dialogue.update(0.2);
    CHECK(dialogue.current("main").empty());
    CHECK(log.entries.back() == "finished long");
    events.quit();
}

TEST_CASE("dialogue system: the events carry the text in the locale shown, and again when it changes")
{
    core::event_bus events;
    events.init();
    event_log log{events};
    runtime::localization strings;
    strings.set_event_bus(&events);
    strings.add_table(table_of("en", {{"speaker.guard", "Guard"}, {"line.hello", "Halt! Who goes there?"}}));
    strings.add_table(table_of("de", {{"speaker.guard", "Wache"}, {"line.hello", "Halt! Wer da?"}}));
    strings.set_default_locale("en");
    strings.set_locale("de-at");
    runtime::dialogue_system dialogue{nullptr, &events, &strings};
    dialogue.add(dialogue_of(R"({ "format": "alphaengine.dialogue", "version": 1, "lines": [
        { "id": "hello", "speaker": "speaker.guard", "text_key": "line.hello", "audio": null, "duration": 3 } ] })"),
                 "test");

    const std::uint64_t id = dialogue.say("hello");
    CHECK(log.last_started.id == id);
    CHECK(log.last_started.speaker == "Wache");
    CHECK(log.last_started.text == "Halt! Wer da?");
    CHECK(log.last_started.channel == "main");
    CHECK(log.last_started.duration == doctest::Approx(3.0));

    dialogue.update(1.0);
    strings.set_locale("en");
    CHECK(log.entries == std::vector<std::string>{"started hello", "relocalized hello"});
    CHECK(log.last_started.relocalized);
    CHECK(log.last_started.speaker == "Guard");
    CHECK(log.last_started.text == "Halt! Who goes there?");
    CHECK(log.last_started.elapsed == doctest::Approx(1.0));
    events.quit();
}

TEST_CASE("dialogue system: audio asked for in de-at falls back to de, and the line lasts as long as it")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    core::event_bus events;
    events.init();
    event_log log{events};
    runtime::localization strings;
    strings.add_table(table_of("de", {{"line.hello", "Halt!"}}));
    strings.set_default_locale("en");
    strings.set_locale("de-at");
    const std::set<std::string> files{"vo/de/hello.ogg", "vo/en/hello.ogg", "vo/en/other.ogg"};
    std::vector<std::string> loaded;
    {
        runtime::dialogue_system dialogue{&mixer,
                                          &events,
                                          &strings,
                                          [&files](const std::string& path) { return files.contains(path); },
                                          [&loaded](const std::string& path)
                                          {
                                              loaded.push_back(path);
                                              return clip_of(0.5);
                                          }};
        dialogue.add(dialogue_of(R"({ "format": "alphaengine.dialogue", "version": 1, "audio": "vo/{locale}/{id}.ogg",
            "lines": [ { "id": "hello", "text_key": "line.hello" }, { "id": "other", "text_key": "line.other" },
                       { "id": "nowhere", "text_key": "line.nowhere" } ] })"),
                     "test");

        dialogue.say("hello");
        CHECK(loaded == std::vector<std::string>{"vo/de/hello.ogg"});
        CHECK(log.last_started.duration == doctest::Approx(0.5));
        CHECK(mixer.voice_counts().real + mixer.voice_counts().virtualized >= 1);
        // The voice plays its half second, and the line ends with it.
        for (int i = 0; i < 4; ++i)
        {
            mixer.update(0.1);
            dialogue.update(0.1);
        }
        CHECK(dialogue.current("main") == "hello");
        for (int i = 0; i < 3; ++i)
        {
            mixer.update(0.1);
            dialogue.update(0.1);
        }
        CHECK(dialogue.current("main").empty());

        // Neither de-at nor de has the other line: the default locale's plays.
        dialogue.say("other");
        CHECK(loaded.back() == "vo/en/other.ogg");
        dialogue.stop_all();
        // No locale has this one: it plays silent, for its text's time.
        loaded.clear();
        dialogue.say("nowhere");
        CHECK(loaded.empty());
        CHECK(log.last_started.duration == doctest::Approx(1.5));
    }
    events.quit();
    mixer.quit();
}

TEST_CASE("dialogue system: an interrupted line's voice fades out and stops")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    runtime::dialogue_system dialogue{&mixer,
                                      nullptr,
                                      nullptr,
                                      [](const std::string&) { return true; },
                                      [](const std::string&) { return clip_of(2.0); }};
    dialogue.add(dialogue_of(R"({ "format": "alphaengine.dialogue", "version": 1, "audio": "vo/{id}.ogg", "lines": [
        { "id": "talk", "text_key": "talk" }, { "id": "shout", "text_key": "shout", "priority": 255 } ] })"),
                 "test");
    dialogue.say("talk");
    mixer.update(0.1);
    dialogue.update(0.1);
    CHECK(mixer.voice_counts().real == 1);
    dialogue.say("shout");
    CHECK(dialogue.current("main") == "shout");
    // The talk fades over its fade while the shout plays, then only the shout is left.
    CHECK(mixer.voice_counts().real + mixer.voice_counts().virtualized == 2);
    for (int i = 0; i < 4; ++i)
    {
        mixer.update(0.05);
        dialogue.update(0.05);
    }
    CHECK(mixer.voice_counts().real + mixer.voice_counts().virtualized == 1);
    mixer.quit();
}
