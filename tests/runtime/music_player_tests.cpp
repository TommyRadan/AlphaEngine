// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/music.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/event_engine.hpp>
#include <runtime/music_player.hpp>

// The player runs over a mixer whose stand-in device the test pulls itself, as the device's thread would, so
// every sample of the music is observable on the mix's clock. At 240 beats a minute a beat is 12000 frames and a
// bar of four 48000.
namespace
{
    constexpr std::size_t k_channels = core::audio::k_mixer_channels;

    struct fake_output : core::audio_output
    {
        bool open(std::uint32_t, std::uint32_t, render_function render, std::string&) override
        {
            *m_render = std::move(render);
            return true;
        }

        void close() override
        {
            *m_render = nullptr;
        }

        std::string name() const override
        {
            return "fake";
        }

        std::shared_ptr<render_function> m_render = std::make_shared<render_function>();
    };

    // A clip of @p frames frames holding @p value on both channels.
    std::shared_ptr<core::audio_clip> constant_clip(std::uint32_t frames, float value)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->samples.assign(static_cast<std::size_t>(frames) * k_channels, value);
        return clip;
    }

    // A clip of @p frames frames rising from 0 by @p sign each frame, on both channels.
    std::shared_ptr<core::audio_clip> ramp_clip(std::uint32_t frames, float sign)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->samples.resize(static_cast<std::size_t>(frames) * k_channels);
        for (std::size_t i = 0; i < frames; ++i)
        {
            clip->samples[i * 2 + 0] = sign * static_cast<float>(i) / 100000.0f;
            clip->samples[i * 2 + 1] = sign * static_cast<float>(i) / 100000.0f;
        }
        return clip;
    }

    std::shared_ptr<const assets::music> music_of(const std::string& text)
    {
        std::string error;
        std::optional<assets::music> parsed = assets::parse_music(text, "test.music.json", error);
        REQUIRE_MESSAGE(parsed.has_value(), error);
        return std::make_shared<const assets::music>(std::move(*parsed));
    }

    // Explore and combat, a bar each, and a stinger on the beat; each clip a constant longer than a bar.
    const char* const k_two_states = R"({
        "format": "alphaengine.music", "version": 1, "tempo": 240, "beats_per_bar": 4,
        "segments": [
            { "name": "explore", "bars": 1, "stems": [ { "clip": "explore" } ] },
            { "name": "combat", "bars": 1, "stems": [ { "clip": "combat" } ] }
        ],
        "states": [
            { "name": "explore", "segments": ["explore"] },
            { "name": "combat", "segments": ["combat"] }
        ],
        "transitions": [ { "from": "*", "to": "combat", "at": "bar" } ],
        "stingers": [ { "name": "hit", "clip": "hit", "at": "beat" } ]
    })";

    // A mixer over a fake device, an event bus and a player over both, its clips from a table.
    struct fixture
    {
        explicit fixture(std::map<std::string, std::shared_ptr<core::audio_clip>> table) : clips{std::move(table)}
        {
            auto output = std::make_unique<fake_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
            events.init();
            player = std::make_unique<runtime::music_player>(
                *mixer,
                &events,
                runtime::music_player::reference_resolver{},
                [this](const std::string& path) -> std::shared_ptr<core::audio_clip>
                {
                    const auto found = clips.find(path);
                    return found != clips.end() ? found->second : nullptr;
                });
            player->set_lookahead(1000);
        }

        ~fixture()
        {
            player.reset();
            events.quit();
            mixer->quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // Renders @p frames frames in blocks of @p block, updating the player and the mixer before each as the
        // engine's frames would, and keeps the left channel of every frame.
        void run(std::size_t frames, std::size_t block = 1000)
        {
            for (std::size_t done = 0; done < frames; done += block)
            {
                player->update();
                mixer->update(0.0);
                const std::size_t count = std::min(block, frames - done);
                std::vector<float> samples(count * k_channels, -2.0f);
                (*render)(samples.data(), count);
                for (std::size_t i = 0; i < count; ++i)
                {
                    left.push_back(samples[i * k_channels]);
                }
            }
        }

        std::map<std::string, std::shared_ptr<core::audio_clip>> clips;
        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        core::event_bus events;
        std::unique_ptr<runtime::music_player> player;
        std::vector<float> left;
    };

    std::map<std::string, std::shared_ptr<core::audio_clip>> two_state_clips()
    {
        return {{"explore", constant_clip(60000, 0.1f)},
                {"combat", constant_clip(60000, 0.4f)},
                {"hit", constant_clip(6000, 0.5f)}};
    }
} // namespace

TEST_CASE("music player: a state change on the next bar starts the new state on that bar's first frame")
{
    fixture music{two_state_clips()};
    REQUIRE(music.player->play(music_of(k_two_states), "explore"));
    CHECK(music.player->state() == "explore");
    CHECK(music.player->is_playing());
    CHECK(music.player->beat_frames() == doctest::Approx(12000.0));

    // The first downbeat is a lookahead in, at frame 1000.
    music.run(20000);
    CHECK(music.left[999] == 0.0f);
    CHECK(music.left[1000] == doctest::Approx(0.1f));

    // Asked at frame 20000, the change lands on the next bar, frame 49000, where explore ends and combat starts.
    REQUIRE(music.player->set_state("combat"));
    CHECK(music.player->state() == "combat");
    music.run(40000);
    CHECK(music.left[48999] == doctest::Approx(0.1f));
    CHECK(music.left[49000] == doctest::Approx(0.4f));
    CHECK(music.left[59999] == doctest::Approx(0.4f));
    CHECK_FALSE(music.player->set_state("menu"));
}

TEST_CASE("music player: a state's segment loops with its tail under the next and its stems in step")
{
    // One bar of two stems, a ramp and the same ramp negated: in step they cancel on every frame.
    const char* const text = R"({
        "format": "alphaengine.music", "version": 1, "tempo": 240,
        "segments": [ { "name": "loop", "bars": 1, "stems": [ { "clip": "up" }, { "clip": "down" } ] } ],
        "states": [ { "name": "loop", "segments": ["loop"] } ]
    })";
    fixture music{{{"up", ramp_clip(50000, 1.0f)}, {"down", ramp_clip(50000, -1.0f)}}};
    music.player->set_lookahead(8000);
    REQUIRE(music.player->play(music_of(text), "loop"));
    music.run(3 * 48000 + 8000, 4000);
    float largest = 0.0f;
    for (const float sample : music.left)
    {
        largest = std::max(largest, std::abs(sample));
    }
    CHECK(largest == 0.0f);
    // Three bars' segments were scheduled back to back: four, with the one to come.
    CHECK(music.player->voices().size() >= 2);
}

TEST_CASE("music player: a segment repeats on its bar with the clip's tail played under the next")
{
    fixture music{two_state_clips()};
    REQUIRE(music.player->play(music_of(k_two_states), "explore"));
    music.run(70000);
    // The second time round starts at 49000 while the first's last 12000 frames play on.
    CHECK(music.left[48999] == doctest::Approx(0.1f));
    CHECK(music.left[49000] == doctest::Approx(0.2f));
    CHECK(music.left[60999] == doctest::Approx(0.2f));
    CHECK(music.left[61000] == doctest::Approx(0.1f));
}

TEST_CASE("music player: a stinger starts on the next beat of the music's grid")
{
    fixture music{two_state_clips()};
    REQUIRE(music.player->play(music_of(k_two_states), "explore"));
    music.run(20000);
    const std::uint64_t frame = music.player->play_stinger("hit");
    // The beats fall on 1000 + 12000 k; the next one at least a lookahead after frame 20000 is 25000.
    CHECK(frame == 25000);
    music.run(10000);
    CHECK(music.left[24999] == doctest::Approx(0.1f));
    CHECK(music.left[25000] == doctest::Approx(0.6f));
    CHECK(music.player->play_stinger("none") == 0);
}

TEST_CASE("music player: beats and bars reach the event bus with the state they belong to")
{
    fixture music{two_state_clips()};
    std::vector<runtime::music_beat> beats;
    std::vector<runtime::music_bar> bars;
    auto on_beat = music.events.subscribe<runtime::music_beat>([&beats](const runtime::music_beat& beat)
                                                               { beats.push_back(beat); });
    auto on_bar =
        music.events.subscribe<runtime::music_bar>([&bars](const runtime::music_bar& bar) { bars.push_back(bar); });
    REQUIRE(music.player->play(music_of(k_two_states), "explore"));
    music.run(20000);
    REQUIRE(music.player->set_state("combat"));
    music.run(40000);
    music.player->update();

    // Explore's beats at 1000, 13000, 25000 and 37000, then combat's from its first bar at 49000.
    REQUIRE(beats.size() >= 5);
    CHECK(beats[0].frame == 1000);
    CHECK(beats[0].state == "explore");
    CHECK(beats[0].bar == 1);
    CHECK(beats[0].beat == 1);
    CHECK(beats[3].frame == 37000);
    CHECK(beats[3].beat == 4);
    CHECK(beats[4].frame == 49000);
    CHECK(beats[4].state == "combat");
    CHECK(beats[4].bar == 1);
    CHECK(beats[4].beat == 1);
    for (std::size_t i = 1; i < beats.size(); ++i)
    {
        CHECK(beats[i].frame - beats[i - 1].frame == 12000);
    }

    // Every change of state lands on a bar.
    REQUIRE(bars.size() >= 2);
    CHECK(bars[0].frame == 1000);
    CHECK(bars[1].frame == 49000);
    CHECK(bars[1].state == "combat");
}

TEST_CASE("music player: a stem following a parameter is turned up and down with it")
{
    const char* const text = R"({
        "format": "alphaengine.music", "version": 1, "tempo": 240,
        "segments": [ { "name": "loop", "bars": 1, "stems": [
            { "clip": "pad" }, { "clip": "drums", "parameter": "intensity", "range": [0.5, 1] } ] } ],
        "states": [ { "name": "loop", "segments": ["loop"] } ]
    })";
    fixture music{{{"pad", constant_clip(60000, 0.1f)}, {"drums", constant_clip(60000, 0.3f)}}};
    REQUIRE(music.player->play(music_of(text), "loop"));
    music.run(10000);
    CHECK(music.left[5000] == doctest::Approx(0.1f));
    music.player->set_parameter("intensity", 0.8f);
    CHECK(music.player->parameter("intensity") == doctest::Approx(0.8f));
    music.run(10000);
    CHECK(music.left[19999] == doctest::Approx(0.4f));
    music.player->set_parameter("intensity", 0.0f);
    music.run(10000);
    CHECK(music.left[29999] == doctest::Approx(0.1f));
}

TEST_CASE("music player: stop ends the music, at once or after a fade")
{
    fixture music{two_state_clips()};
    REQUIRE(music.player->play(music_of(k_two_states), "explore"));
    music.run(5000);
    music.player->stop(0.0);
    CHECK_FALSE(music.player->is_playing());
    music.run(2000);
    CHECK(music.left.back() == 0.0f);
    CHECK(music.player->voices().empty());

    // A faded stop keeps the music's voices until the fade is done, though the caller let go of the music.
    REQUIRE(music.player->play(music_of(k_two_states), "explore"));
    music.run(5000);
    music.player->stop(0.1);
    music.run(1000);
    CHECK_FALSE(music.player->voices().empty());
    music.run(10000);
    CHECK(music.left.back() == 0.0f);
    CHECK(music.player->voices().empty());
}
