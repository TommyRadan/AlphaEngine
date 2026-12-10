// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <assets/dialogue.hpp>
#include <assets/viseme_track.hpp>
#include <assets/visemes.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/event_engine.hpp>
#include <core/math/constants.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/lip_sync.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// The engine's lip sync: a dialogue line said from a node moves the face of
// the animator under it, from the line's track or its audio, following the
// voice, and the mouth comes to rest when the line ends.
namespace
{
    using assets::viseme;

    assets::dialogue dialogue_of(const std::string& text)
    {
        std::string error;
        std::optional<assets::dialogue> parsed = assets::parse_dialogue(text, "test.dialogue.json", error);
        REQUIRE_MESSAGE(parsed.has_value(), error);
        return *parsed;
    }

    // Half a second of a voiced tone at 48 kHz, stereo.
    std::shared_ptr<core::audio_clip> voiced_clip()
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = 24000;
        clip->samples.resize(static_cast<std::size_t>(clip->frame_count) * core::audio::k_mixer_channels);
        for (std::size_t i = 0; i < clip->frame_count; ++i)
        {
            const float t = static_cast<float>(i) / 48000.0f;
            const float value = 0.3f * std::sin(core::math::two_pi * 140.0f * t);
            clip->samples[i * 2 + 0] = value;
            clip->samples[i * 2 + 1] = value;
        }
        return clip;
    }

    // Half a second of @p channels channels: a voiced tone over its first
    // quarter second, then silence.
    std::shared_ptr<core::audio_clip> half_voiced_clip(std::uint32_t channels)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->channels = channels;
        clip->source_channels = std::min(channels, 2u);
        clip->ambisonic = channels == 4;
        clip->frame_count = 24000;
        clip->samples.resize(static_cast<std::size_t>(clip->frame_count) * channels);
        for (std::size_t i = 0; i < clip->frame_count / 2; ++i)
        {
            const float t = static_cast<float>(i) / 48000.0f;
            const float value = 0.3f * std::sin(core::math::two_pi * 140.0f * t);
            for (std::size_t c = 0; c < channels; ++c)
            {
                clip->samples[i * channels + c] = value;
            }
        }
        return clip;
    }

    struct fixture
    {
        fixture()
        {
            mixer.init();
            events.init();
            scenes.init();
            speaker = &scenes.persistent_scene().create_node(core::string_id{"speaker"});
            runtime::node& head = scenes.persistent_scene().create_node(core::string_id{"head"}, speaker);
            face = head.add_component(
                runtime::animator_component{std::make_shared<const runtime::animation::skeleton>(
                                                std::vector<runtime::animation::skeleton_joint>{{.name = "root"}}),
                                            {}});
            dialogue.add(dialogue_of(R"({ "format": "alphaengine.dialogue", "version": 1, "audio": "vo/{id}.ogg",
                "lines": [ { "id": "tracked", "text_key": "a" }, { "id": "estimated", "text_key": "b" } ] })"),
                         "test");
        }

        ~fixture()
        {
            scenes.quit();
            events.quit();
            mixer.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // A frame: the fixed step, the mixer, the dialogue and the lip sync, as the engine runs them.
        void frame()
        {
            face->advance(1.0 / 60.0);
            mixer.update(1.0 / 60.0);
            dialogue.update(1.0 / 60.0);
            lips.update();
            events.flush();
        }

        std::shared_ptr<core::audio_clip> clip() const
        {
            return channels != 0 ? half_voiced_clip(channels) : voiced_clip();
        }

        float jaw() const
        {
            return face->face_shape(assets::face_shape::jaw_open);
        }

        core::audio mixer{nullptr, nullptr};
        core::event_bus events;
        runtime::localization strings;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::node* speaker{nullptr};
        runtime::animator_component* face{nullptr};
        std::set<std::string> loaded_tracks;
        // The channels of the clip every line speaks: 0 for the stereo voiced_clip.
        std::uint32_t channels{0};
        runtime::dialogue_system dialogue{&mixer,
                                          &events,
                                          &strings,
                                          [](const std::string&) { return true; },
                                          [this](const std::string&) { return clip(); }};
        runtime::lip_sync_system lips{&mixer,
                                      &events,
                                      [this](const std::string& path) -> std::shared_ptr<const assets::viseme_track>
                                      {
                                          loaded_tracks.insert(path);
                                          if (path != "vo/tracked.visemes.json")
                                          {
                                              return nullptr;
                                          }
                                          auto track = std::make_shared<assets::viseme_track>();
                                          track->duration = 0.5f;
                                          track->keys = {{0.0f, viseme::sil}, {0.1f, viseme::oh}, {0.4f, viseme::sil}};
                                          return track;
                                      }};
    };
} // namespace

TEST_CASE("lip sync: a line said from a node plays its track on the face under it, following its voice")
{
    fixture f;
    REQUIRE(runtime::lip_sync_system::face_of(*f.speaker) == f.face);
    runtime::dialogue_say_options options;
    options.speaker = f.speaker;
    f.dialogue.say("tracked", options);
    f.events.flush();
    CHECK(f.loaded_tracks.contains("vo/tracked.visemes.json"));
    CHECK(f.lips.speaking() == 1);
    CHECK(f.lips.tracked() == 1);
    CHECK(f.face->speaking());

    float widest = 0.0f;
    for (int i = 0; i < 20; ++i)
    {
        f.frame();
        widest = std::max(widest, f.face->viseme_weight(viseme::oh));
    }
    CHECK(widest > 0.9f);
    CHECK(f.jaw() > 0.3f);
    // The line ends with its voice, and the mouth comes to rest.
    for (int i = 0; i < 60; ++i)
    {
        f.frame();
    }
    CHECK(f.lips.speaking() == 0);
    CHECK_FALSE(f.face->speaking());
    CHECK(f.jaw() == 0.0f);
}

TEST_CASE("lip sync: a line without a track moves the face from its voice, and a line in no place moves none")
{
    fixture f;
    runtime::dialogue_say_options options;
    options.speaker = f.speaker;
    f.dialogue.say("estimated", options);
    f.events.flush();
    CHECK(f.lips.speaking() == 1);
    CHECK(f.lips.tracked() == 0);
    float widest = 0.0f;
    for (int i = 0; i < 20; ++i)
    {
        f.frame();
        widest = std::max(widest, f.jaw());
    }
    CHECK(widest > 0.3f);

    // Cut short, the mouth eases back.
    f.dialogue.stop_all();
    f.events.flush();
    CHECK(f.lips.speaking() == 0);
    for (int i = 0; i < 60; ++i)
    {
        f.frame();
    }
    CHECK(f.jaw() == 0.0f);

    f.dialogue.say("estimated");
    f.events.flush();
    CHECK(f.lips.speaking() == 0);
}

TEST_CASE("lip sync: a line's estimate reads its clip by the clip's own channels")
{
    // Read with another stride, the quarter second of tone would end at
    // another time: twice as late for four channels, half as soon for one.
    for (const std::uint32_t channels : {1u, 4u})
    {
        CAPTURE(channels);
        fixture f;
        f.channels = channels;
        runtime::dialogue_say_options options;
        options.speaker = f.speaker;
        f.dialogue.say("estimated", options);
        f.events.flush();
        REQUIRE(f.lips.speaking() == 1);

        // Voiced through 0.2 s, the mouth is still at its widest there.
        float widest = 0.0f;
        for (int i = 0; i < 12; ++i)
        {
            f.frame();
            widest = std::max(widest, f.jaw());
        }
        CHECK(widest > 0.3f);
        CHECK(f.jaw() > widest * 0.9f);

        // Silent after a quarter second, the mouth has closed most of the way by 0.4 s.
        for (int i = 12; i < 24; ++i)
        {
            f.frame();
        }
        CHECK(f.lips.speaking() == 1);
        CHECK(f.jaw() < widest * 0.3f);
    }
}
