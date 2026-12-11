// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_settings.hpp>
#include <core/audio/audio_types.hpp>
#include <core/log.hpp>
#include <core/settings_registry.hpp>
#include <tests/support/test_support.hpp>

// core::audio is driven here through a stand-in playback device: the test pulls the mix itself, as the device's
// thread would, so what reaches the mix and when is observable block by block.
namespace
{
    constexpr std::size_t k_channels = core::audio::k_mixer_channels;
    constexpr float k_left = 0.5f;
    constexpr float k_right = 0.25f;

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

        // The render function the mixer handed the device, reachable after the output moved into the mixer.
        std::shared_ptr<render_function> m_render = std::make_shared<render_function>();
    };

    // A mixer over a fake device, and a way to pull blocks from it.
    struct fixture
    {
        fixture()
        {
            auto output = std::make_unique<fake_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
        }

        ~fixture()
        {
            mixer->quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // Renders @p frames frames, as the device would ask for them.
        std::vector<float> pull(std::size_t frames) const
        {
            std::vector<float> block(frames * k_channels, -2.0f);
            (*render)(block.data(), frames);
            return block;
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
    };

    // A clip of @p frames frames holding k_left on the left channel and k_right on the right.
    std::shared_ptr<core::audio_clip> make_clip(std::uint32_t frames)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->samples.resize(static_cast<std::size_t>(frames) * k_channels);
        for (std::size_t i = 0; i < frames; ++i)
        {
            clip->samples[i * 2 + 0] = k_left;
            clip->samples[i * 2 + 1] = k_right;
        }
        return clip;
    }

    core::audio_play_params params_for(std::shared_ptr<core::audio_clip> clip, bool loop = false)
    {
        core::audio_play_params params;
        params.clip = std::move(clip);
        params.loop = loop;
        return params;
    }

    bool silent(const std::vector<float>& block)
    {
        for (const float sample : block)
        {
            if (sample != 0.0f)
            {
                return false;
            }
        }
        return true;
    }
} // namespace

TEST_CASE("audio: a voice is heard from the next block the device pulls")
{
    fixture audio;
    REQUIRE(audio.mixer->is_available());
    CHECK(silent(audio.pull(4)));

    const core::audio_voice_id voice = audio.mixer->play(params_for(make_clip(64), true));
    CHECK(audio.mixer->is_playing(voice));

    const std::vector<float> block = audio.pull(4);
    CHECK(block[0] == doctest::Approx(k_left));
    CHECK(block[1] == doctest::Approx(k_right));
    CHECK(block[6] == doctest::Approx(k_left));
    CHECK(block[7] == doctest::Approx(k_right));
}

TEST_CASE("audio: changes reach the mix in the order they were made")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(params_for(make_clip(64), true));
    audio.mixer->set_gain(voice, 0.5f);
    audio.mixer->set_gain(voice, 2.0f);
    audio.mixer->set_pan(voice, 1.0f);

    // Pan 1 silences the left channel; the right one plays at the last gain.
    const std::vector<float> block = audio.pull(2);
    CHECK(block[0] == doctest::Approx(0.0f));
    CHECK(block[1] == doctest::Approx(k_right * 2.0f));
}

TEST_CASE("audio: a voice that plays to its end is no longer playing, and its slot is reused")
{
    fixture audio;
    std::shared_ptr<core::audio_clip> clip = make_clip(8);
    const std::weak_ptr<core::audio_clip> watched = clip;
    const core::audio_voice_id first = audio.mixer->play(params_for(clip));
    clip.reset();

    const std::vector<float> block = audio.pull(16);
    CHECK(block[7 * 2] == doctest::Approx(k_left));
    CHECK(block[8 * 2] == doctest::Approx(0.0f));
    CHECK_FALSE(audio.mixer->is_playing(first));

    // The main thread's hand-over frees the slot and lets the clip go.
    audio.mixer->update(0.0);
    CHECK(watched.expired());

    const core::audio_voice_id second = audio.mixer->play(params_for(make_clip(8)));
    CHECK(second.index == first.index);
    CHECK(second.generation != first.generation);
    CHECK(audio.mixer->is_playing(second));
    CHECK_FALSE(audio.mixer->is_playing(first));
}

TEST_CASE("audio: a voice's playback position is where the mix's last block left it, in seconds of its clip")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(params_for(make_clip(48000)));
    CHECK(audio.mixer->playback_position(voice) == 0.0);
    audio.pull(4800);
    CHECK(audio.mixer->playback_position(voice) == doctest::Approx(0.1));
    audio.pull(2400);
    CHECK(audio.mixer->playback_position(voice) == doctest::Approx(0.15));

    // A voice that is not playing has no place.
    audio.mixer->stop(voice);
    CHECK(audio.mixer->playback_position(voice) == 0.0);
    CHECK(audio.mixer->playback_position(core::audio_voice_id{}) == 0.0);
}

TEST_CASE("audio: a stopped voice keeps its clip alive until the mix has applied the stop")
{
    fixture audio;
    std::shared_ptr<core::audio_clip> clip = make_clip(64);
    const std::weak_ptr<core::audio_clip> watched = clip;
    const core::audio_voice_id voice = audio.mixer->play(params_for(clip, true));
    clip.reset();
    CHECK_FALSE(silent(audio.pull(4)));

    audio.mixer->stop(voice);
    CHECK_FALSE(audio.mixer->is_playing(voice));
    audio.mixer->update(0.0);
    CHECK_FALSE(watched.expired());

    CHECK(silent(audio.pull(4)));
    audio.mixer->update(0.0);
    CHECK(watched.expired());
}

TEST_CASE("audio: at a time scale of 0 every voice holds its place in silence")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(params_for(make_clip(8)));
    audio.mixer->set_time_scale(0.0f);
    CHECK(silent(audio.pull(64)));
    CHECK(audio.mixer->is_playing(voice));

    audio.mixer->set_time_scale(1.0f);
    const std::vector<float> block = audio.pull(16);
    CHECK(block[0] == doctest::Approx(k_left));
    CHECK(block[8 * 2] == doctest::Approx(0.0f));
    CHECK_FALSE(audio.mixer->is_playing(voice));
}

TEST_CASE("audio: an unscaled voice plays at real time while the game's time scale is 0")
{
    fixture audio;
    core::audio_play_params params = params_for(make_clip(8));
    params.unscaled = true;
    const core::audio_voice_id unscaled = audio.mixer->play(params);
    const core::audio_voice_id scaled = audio.mixer->play(params_for(make_clip(64)));
    audio.mixer->set_time_scale(0.0f);

    const std::vector<float> block = audio.pull(16);
    CHECK(block[0] == doctest::Approx(k_left));
    CHECK(block[8 * 2] == doctest::Approx(0.0f));
    audio.mixer->update(0.0);
    CHECK_FALSE(audio.mixer->is_playing(unscaled));
    CHECK(audio.mixer->is_playing(scaled));
    CHECK(silent(audio.pull(64)));
}

TEST_CASE("audio: a suspended mix holds every voice in silence, an unscaled one too, and resuming plays on")
{
    fixture audio;
    core::audio_play_params params = params_for(make_clip(8));
    params.unscaled = true;
    const core::audio_voice_id voice = audio.mixer->play(params);
    audio.mixer->set_suspended(true);
    CHECK(audio.mixer->suspended());
    CHECK(silent(audio.pull(64)));
    CHECK(audio.mixer->is_playing(voice));

    audio.mixer->set_suspended(false);
    const std::vector<float> block = audio.pull(16);
    CHECK(block[0] == doctest::Approx(k_left));
    CHECK(block[8 * 2] == doctest::Approx(0.0f));
}

TEST_CASE("audio: changes made while the command queue is full are held back, not lost")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(params_for(make_clip(64), true));
    constexpr int k_changes = 10000;
    for (int i = 0; i < k_changes; ++i)
    {
        audio.mixer->set_gain(voice, i == k_changes - 1 ? 0.25f : 0.0f);
    }

    // Each pull drains the queue; each hand-over refills it from what was held back.
    for (int round = 0; round < 8; ++round)
    {
        audio.pull(1);
        audio.mixer->update(0.0);
    }
    const std::vector<float> block = audio.pull(1);
    CHECK(block[0] == doctest::Approx(k_left * 0.25f));
}

TEST_CASE("audio: without a device the hand-over advances the voices itself")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    CHECK_FALSE(mixer.is_available());

    // A tenth of a second of audio, played in two frames of a twentieth each.
    const core::audio_voice_id voice = mixer.play(params_for(make_clip(core::audio::k_mixer_sample_rate / 10)));
    CHECK(mixer.is_playing(voice));
    mixer.update(0.05);
    CHECK(mixer.is_playing(voice));
    mixer.update(0.06);
    CHECK_FALSE(mixer.is_playing(voice));
    mixer.quit();
}

TEST_CASE("audio: the mix runs on another thread while the main thread plays and stops voices" *
          doctest::skip(!alpha::config::threads))
{
    fixture audio;
    std::atomic<bool> running{true};
    std::atomic<std::size_t> blocks{0};
    std::thread device{[&]
                       {
                           std::vector<float> block(256 * k_channels);
                           while (running.load(std::memory_order_relaxed))
                           {
                               (*audio.render)(block.data(), 256);
                               blocks.fetch_add(1, std::memory_order_relaxed);
                           }
                       }};

    // Wait for the device thread's first block, so the loop below runs while
    // the mix is running on that thread instead of possibly finishing first.
    // The wait is bounded: a device thread that never mixes ends the case with a message, not the run.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
    while (blocks.load(std::memory_order_relaxed) == 0 && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    if (blocks.load(std::memory_order_relaxed) == 0)
    {
        running.store(false, std::memory_order_relaxed);
        device.join();
        FAIL("the device thread mixed no block");
    }

    std::vector<core::audio_voice_id> voices;
    for (int i = 0; i < 2000; ++i)
    {
        voices.push_back(audio.mixer->play(params_for(make_clip(512), i % 3 == 0)));
        if (voices.size() > 8)
        {
            audio.mixer->stop(voices.front());
            voices.erase(voices.begin());
        }
        audio.mixer->set_time_scale(i % 5 == 0 ? 0.5f : 1.0f);
        audio.mixer->update(0.001);
    }
    running.store(false, std::memory_order_relaxed);
    device.join();
    audio.mixer->update(0.0);

    CHECK(blocks.load() > 0);
    for (const core::audio_voice_id voice : voices)
    {
        audio.mixer->stop(voice);
    }
}

TEST_CASE("audio buses: the mixer starts with master and its music, effects, voice and ui buses")
{
    core::audio mixer{nullptr, nullptr};
    CHECK(mixer.bus_count() == 5);
    CHECK(mixer.find_bus("master") == core::audio_buses::master);
    CHECK(mixer.find_bus("music") == core::audio_buses::music);
    CHECK(mixer.find_bus("ui") == core::audio_buses::ui);
    CHECK(mixer.find_bus("nope") == core::audio_buses::none);
    CHECK(mixer.bus_name(core::audio_buses::voice) == "voice");
    CHECK(mixer.bus_parent(core::audio_buses::effects) == core::audio_buses::master);
    CHECK(mixer.bus_parent(core::audio_buses::master) == core::audio_buses::none);

    const core::audio_bus_id footsteps = mixer.add_bus("footsteps", core::audio_buses::effects);
    CHECK(footsteps == 5);
    CHECK(mixer.bus_parent(footsteps) == core::audio_buses::effects);
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        CHECK(mixer.add_bus("footsteps") == core::audio_buses::none);
        CHECK(mixer.add_bus("", core::audio_buses::master) == core::audio_buses::none);
        CHECK(mixer.add_bus("orphan", 99) == core::audio_buses::none);
    }
    CHECK(mixer.bus_count() == 6);
}

TEST_CASE("audio buses: a voice is scaled by its bus's volume and every parent's, and silent under a muted one")
{
    fixture audio;
    const core::audio_bus_id footsteps = audio.mixer->add_bus("footsteps", core::audio_buses::effects);
    core::audio_play_params params = params_for(make_clip(4096), true);
    params.bus = footsteps;
    audio.mixer->play(params);
    audio.mixer->set_bus_volume(footsteps, 0.5f);
    audio.mixer->set_bus_volume(core::audio_buses::effects, 0.5f);
    audio.mixer->set_bus_volume(core::audio_buses::master, 0.8f);
    CHECK(audio.mixer->bus_volume(footsteps) == 0.5f);

    // The first block ramps from the old gains to the new; the next is at them.
    audio.pull(core::audio::k_block_frames);
    std::vector<float> block = audio.pull(8);
    CHECK(block[0] == doctest::Approx(k_left * 0.5f * 0.5f * 0.8f));
    CHECK(block[1] == doctest::Approx(k_right * 0.5f * 0.5f * 0.8f));
    // What reached the footsteps bus, before its volume.
    CHECK(audio.mixer->bus_level(footsteps) == doctest::Approx(k_left));

    audio.mixer->set_bus_muted(core::audio_buses::effects, true);
    CHECK(audio.mixer->bus_muted(core::audio_buses::effects));
    audio.pull(core::audio::k_block_frames);
    CHECK(silent(audio.pull(8)));
    // Unmuted, the volume it kept applies again.
    audio.mixer->set_bus_muted(core::audio_buses::effects, false);
    audio.pull(core::audio::k_block_frames);
    block = audio.pull(8);
    CHECK(block[0] == doctest::Approx(k_left * 0.5f * 0.5f * 0.8f));
}

TEST_CASE("audio buses: a volume change ramps across a block rather than stepping")
{
    fixture audio;
    audio.mixer->play(params_for(make_clip(4096), true));
    audio.pull(8);
    audio.mixer->set_bus_volume(core::audio_buses::master, 0.0f);
    const std::vector<float> block = audio.pull(core::audio::k_block_frames);
    // Falling from full to nothing a little each frame.
    CHECK(block[0] < k_left);
    CHECK(block[0] > k_left * 0.9f);
    CHECK(block[(core::audio::k_block_frames / 2) * 2] == doctest::Approx(k_left * 0.5f).epsilon(0.02));
    CHECK(block[(core::audio::k_block_frames - 1) * 2] == doctest::Approx(0.0f));
}

TEST_CASE("audio buses: a playing voice moves to another bus")
{
    fixture audio;
    core::audio_play_params params = params_for(make_clip(4096), true);
    params.bus = core::audio_buses::music;
    const core::audio_voice_id voice = audio.mixer->play(params);
    audio.mixer->set_bus_muted(core::audio_buses::music, true);
    audio.pull(core::audio::k_block_frames);
    CHECK(silent(audio.pull(8)));
    audio.mixer->set_bus(voice, core::audio_buses::ui);
    const std::vector<float> block = audio.pull(8);
    CHECK(block[0] == doctest::Approx(k_left));
}

TEST_CASE("audio buses: music ducks under dialogue and comes back once it stops")
{
    fixture audio;
    core::audio_play_params music = params_for(make_clip(48000), true);
    music.bus = core::audio_buses::music;
    audio.mixer->play(music);
    core::audio_duck_params rule;
    rule.target = core::audio_buses::music;
    rule.trigger = core::audio_buses::voice;
    rule.amount_db = -12.0f;
    rule.attack = 0.05f;
    rule.release = 0.2f;
    REQUIRE(audio.mixer->add_duck(rule) != 0);

    audio.pull(4800);
    CHECK(audio.mixer->bus_duck_gain(core::audio_buses::music) == 1.0f);
    CHECK(audio.pull(8)[0] == doctest::Approx(k_left));

    // Dialogue starts: within a few attack times the music is 12 dB down.
    core::audio_play_params line = params_for(make_clip(48000 / 2));
    line.bus = core::audio_buses::voice;
    const core::audio_voice_id dialogue = audio.mixer->play(line);
    audio.pull(9600);
    const float ducked = std::pow(10.0f, -12.0f / 20.0f);
    CHECK(audio.mixer->bus_duck_gain(core::audio_buses::music) == doctest::Approx(ducked).epsilon(0.02));
    CHECK(audio.mixer->bus_level(core::audio_buses::music) == doctest::Approx(k_left));

    // Dialogue ends: the music comes back over the release.
    audio.mixer->stop(dialogue);
    audio.pull(48000);
    CHECK(audio.mixer->bus_duck_gain(core::audio_buses::music) == doctest::Approx(1.0f).epsilon(0.01));
}

TEST_CASE("audio buses: a removed ducking rule lets its target go, and a rule needs two known buses")
{
    fixture audio;
    core::audio_play_params line = params_for(make_clip(48000), true);
    line.bus = core::audio_buses::voice;
    audio.mixer->play(line);
    core::audio_duck_params rule;
    rule.attack = 0.0f;
    const core::audio_duck_id id = audio.mixer->add_duck(rule);
    audio.pull(1024);
    CHECK(audio.mixer->bus_duck_gain(core::audio_buses::music) < 0.5f);
    audio.mixer->remove_duck(id);
    audio.pull(1024);
    CHECK(audio.mixer->bus_duck_gain(core::audio_buses::music) == 1.0f);

    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    rule.trigger = rule.target;
    CHECK(audio.mixer->add_duck(rule) == 0);
    rule.trigger = 42;
    CHECK(audio.mixer->add_duck(rule) == 0);
}

TEST_CASE("audio buses: a snapshot blends the buses it names to its volumes over its time")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    mixer.set_bus_volume(core::audio_buses::music, 1.0f);
    core::audio_snapshot combat;
    combat.buses.push_back({core::audio_buses::music, 0.2f, false});
    combat.buses.push_back({core::audio_buses::ui, 0.0f, true});
    mixer.define_snapshot("combat", combat);
    CHECK(mixer.find_snapshot("combat") != nullptr);
    CHECK_FALSE(mixer.apply_snapshot("calm", 1.0));

    REQUIRE(mixer.apply_snapshot("combat", 1.0));
    CHECK(mixer.snapshot_blending());
    mixer.update(0.5);
    CHECK(mixer.bus_volume(core::audio_buses::music) == doctest::Approx(0.6f));
    // A bus the snapshot mutes is muted once the blend ends.
    CHECK_FALSE(mixer.bus_muted(core::audio_buses::ui));
    mixer.update(0.5);
    CHECK_FALSE(mixer.snapshot_blending());
    CHECK(mixer.bus_volume(core::audio_buses::music) == doctest::Approx(0.2f));
    CHECK(mixer.bus_muted(core::audio_buses::ui));
    // Buses it does not name keep what they have.
    CHECK(mixer.bus_volume(core::audio_buses::effects) == 1.0f);

    // Captured and applied at once, the state comes back as it was.
    const core::audio_snapshot now = mixer.capture_snapshot();
    CHECK(now.buses.size() == mixer.bus_count());
    mixer.set_bus_volume(core::audio_buses::music, 1.0f);
    mixer.set_bus_muted(core::audio_buses::ui, false);
    mixer.apply_snapshot(now, 0.0);
    CHECK(mixer.bus_volume(core::audio_buses::music) == doctest::Approx(0.2f));
    CHECK(mixer.bus_muted(core::audio_buses::ui));
    mixer.quit();
}

TEST_CASE("audio buses: setting a bus by hand ends the blend for that bus alone")
{
    core::audio mixer{nullptr, nullptr};
    core::audio_snapshot quiet;
    quiet.buses.push_back({core::audio_buses::music, 0.0f, false});
    quiet.buses.push_back({core::audio_buses::effects, 0.0f, false});
    mixer.apply_snapshot(quiet, 2.0);
    mixer.update(1.0);
    mixer.set_bus_volume(core::audio_buses::music, 0.7f);
    mixer.update(1.0);
    CHECK(mixer.bus_volume(core::audio_buses::music) == 0.7f);
    CHECK(mixer.bus_volume(core::audio_buses::effects) == doctest::Approx(0.0f));
}

TEST_CASE("audio settings: the audio section sets the built-in buses' volumes, and reads them back")
{
    core::audio_settings settings;
    core::settings_registry registry;
    core::register_settings(registry, settings);
    registry.apply_json(R"({"audio": {"music_volume": 0.4, "ui_volume": 0.0, "voice_volume": 9}})");
    CHECK(settings.music_volume == doctest::Approx(0.4f));
    CHECK(settings.ui_volume == 0.0f);
    // Out of range: skipped, keeping the default.
    CHECK(settings.voice_volume == 1.0f);
    CHECK_FALSE(registry.help_lines_for("audio").empty());

    core::audio mixer{nullptr, nullptr};
    core::apply_settings(mixer, settings);
    CHECK(mixer.bus_volume(core::audio_buses::music) == doctest::Approx(0.4f));
    CHECK(mixer.bus_volume(core::audio_buses::ui) == 0.0f);

    mixer.set_bus_volume(core::audio_buses::effects, 0.3f);
    const core::audio_settings captured = core::capture_settings(mixer);
    CHECK(captured.effects_volume == doctest::Approx(0.3f));
    const nlohmann::json values = core::to_json(captured);
    CHECK(values["effects_volume"].get<float>() == doctest::Approx(0.3f));
    CHECK(values["master_volume"].get<float>() == 1.0f);
}

TEST_CASE("audio effects on buses: a bus runs its effects on what it sums, and a removed one no more")
{
    fixture audio;
    core::audio_play_params params = params_for(make_clip(48000), true);
    params.bus = core::audio_buses::music;
    audio.mixer->play(params);

    core::audio_effect_params high_pass;
    high_pass.type = core::audio_effect_type::high_pass;
    high_pass.frequency = 1000.0f;
    const core::audio_effect_id filter = audio.mixer->add_effect(core::audio_buses::music, high_pass);
    REQUIRE(filter != 0);
    CHECK(audio.mixer->effect_bus(filter) == core::audio_buses::music);
    CHECK(audio.mixer->bus_effects(core::audio_buses::music) == std::vector<core::audio_effect_id>{filter});
    CHECK(audio.mixer->bus_effects(core::audio_buses::effects).empty());

    // The clip is a constant level, which a high-pass takes out once it settles.
    audio.pull(4096);
    std::vector<float> block = audio.pull(8);
    CHECK(std::abs(block[0]) < 1e-3f);
    CHECK(audio.mixer->bus_level(core::audio_buses::music) < 1e-3f);

    audio.mixer->remove_effect(filter);
    CHECK(audio.mixer->effect_bus(filter) == core::audio_buses::none);
    CHECK(audio.mixer->bus_effects(core::audio_buses::music).empty());
    audio.pull(8);
    block = audio.pull(8);
    CHECK(block[0] == doctest::Approx(k_left));
    CHECK(block[1] == doctest::Approx(k_right));
}

TEST_CASE("audio effects on buses: a parameter change reaches the effect from the next block")
{
    fixture audio;
    audio.mixer->play(params_for(make_clip(48000), true));
    core::audio_effect_params limiter;
    limiter.type = core::audio_effect_type::limiter;
    limiter.threshold_db = 0.0f;
    const core::audio_effect_id effect = audio.mixer->add_effect(core::audio_buses::master, limiter);
    std::vector<float> block = audio.pull(8);
    CHECK(block[0] == doctest::Approx(k_left));

    // Down to about a quarter: both channels by the gain that holds the louder one there.
    limiter.threshold_db = -12.0f;
    limiter.type = core::audio_effect_type::reverb;
    CHECK(audio.mixer->set_effect_params(effect, limiter));
    const core::audio_effect_params* stored = audio.mixer->effect_params(effect);
    REQUIRE(stored != nullptr);
    CHECK(stored->type == core::audio_effect_type::limiter);
    CHECK(stored->threshold_db == -12.0f);
    block = audio.pull(8);
    const float ceiling = std::pow(10.0f, -12.0f / 20.0f);
    CHECK(block[0] == doctest::Approx(ceiling));
    CHECK(block[1] == doctest::Approx(k_right * ceiling / k_left));

    CHECK_FALSE(audio.mixer->set_effect_params(effect + 100, limiter));
    CHECK(audio.mixer->effect_params(effect + 100) == nullptr);
}

TEST_CASE("audio effects on buses: a reverb's tail rings on after its voices stop")
{
    fixture audio;
    core::audio_effect_params reverb;
    reverb.type = core::audio_effect_type::reverb;
    reverb.room_size = 0.8f;
    reverb.mix = 0.5f;
    audio.mixer->add_effect(core::audio_buses::effects, reverb);
    core::audio_play_params params = params_for(make_clip(2048));
    params.bus = core::audio_buses::effects;
    const core::audio_voice_id voice = audio.mixer->play(params);
    audio.pull(4096);
    audio.mixer->update(0.0);
    CHECK_FALSE(audio.mixer->is_playing(voice));
    CHECK_FALSE(silent(audio.pull(core::audio::k_block_frames)));
    CHECK(audio.mixer->bus_level(core::audio_buses::effects) > 0.0f);
}

TEST_CASE("audio effects on buses: a chain takes a few effects, on a known bus")
{
    core::audio mixer{nullptr, nullptr};
    core::audio_effect_params params;
    for (std::size_t index = 0; index < core::audio::k_max_bus_effects; ++index)
    {
        CHECK(mixer.add_effect(core::audio_buses::ui, params) != 0);
    }
    CHECK(mixer.add_effect(core::audio_buses::ui, params) == 0);
    CHECK(mixer.add_effect(core::audio_buses::none, params) == 0);
    CHECK(mixer.add_effect(99, params) == 0);

    // The ids are told apart, and each is the effect it was added as.
    const std::vector<core::audio_effect_id> ids = mixer.bus_effects(core::audio_buses::ui);
    REQUIRE(ids.size() == core::audio::k_max_bus_effects);
    CHECK(ids[0] != ids[1]);
    mixer.remove_effect(ids[1]);
    const std::vector<core::audio_effect_id> left = mixer.bus_effects(core::audio_buses::ui);
    CHECK(left == std::vector<core::audio_effect_id>{ids[0], ids[2], ids[3]});
    CHECK(mixer.add_effect(core::audio_buses::ui, params) != 0);
}

TEST_CASE("audio: a spatial voice is turned down by its distance curve")
{
    // The level of a spatial voice at @p distance straight ahead of the listener, with @p attenuation.
    const auto level = [](float distance, const core::audio_attenuation& attenuation)
    {
        fixture audio;
        const core::audio::listener_token listener = audio.mixer->attach_listener();
        audio.mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
        core::audio_play_params params = params_for(make_clip(4096), true);
        params.spatial = true;
        params.position = {0.0f, 0.0f, distance};
        params.curve = attenuation.curve;
        params.min_distance = attenuation.min_distance;
        params.max_distance = attenuation.max_distance;
        params.rolloff = attenuation.rolloff;
        params.curve_points.assign(attenuation.points.begin(), attenuation.points.begin() + attenuation.point_count);
        audio.mixer->play(params);
        audio.mixer->update(0.0);
        return audio.pull(8)[0];
    };

    core::audio_attenuation inverse;
    inverse.curve = core::audio_distance_curve::inverse;
    inverse.min_distance = 1.0f;
    inverse.max_distance = 100.0f;
    const float near_level = level(0.5f, inverse);
    REQUIRE(near_level > 0.0f);
    CHECK(level(10.0f, inverse) / near_level == doctest::Approx(0.1f));

    core::audio_attenuation custom;
    custom.curve = core::audio_distance_curve::custom;
    custom.points[0] = {0.0f, 1.0f};
    custom.points[1] = {8.0f, 0.25f};
    custom.point_count = 2;
    CHECK(level(4.0f, custom) / near_level == doctest::Approx(0.625f));
}

TEST_CASE("audio: a playing voice takes a new distance curve")
{
    fixture audio;
    const core::audio::listener_token listener = audio.mixer->attach_listener();
    audio.mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    core::audio_play_params params = params_for(make_clip(4096), true);
    params.spatial = true;
    params.position = {0.0f, 0.0f, 25.0f};
    params.min_distance = 1.0f;
    params.max_distance = 50.0f;
    const core::audio_voice_id voice = audio.mixer->play(params);
    audio.mixer->update(0.0);
    const float linear = audio.pull(8)[0];

    core::audio_attenuation exponential;
    exponential.curve = core::audio_distance_curve::exponential;
    exponential.min_distance = 1.0f;
    exponential.max_distance = 50.0f;
    exponential.rolloff = 1.0f;
    audio.mixer->set_attenuation(voice, exponential);
    const float after = audio.pull(8)[0];
    // Linear at 25 of 1..50 is 25/49 of full gain; exponential at 25 is 1/25.
    CHECK(after / linear == doctest::Approx((1.0f / 25.0f) / (25.0f / 49.0f)));
}

TEST_CASE("audio: an occluded voice is turned down and muffled, eased over a few blocks")
{
    // A clip at the Nyquist frequency: left and right flip sign every frame, which a low-pass all but removes.
    auto clip = std::make_shared<core::audio_clip>();
    clip->frame_count = 48000;
    clip->samples.resize(static_cast<std::size_t>(clip->frame_count) * k_channels);
    for (std::size_t i = 0; i < clip->frame_count; ++i)
    {
        const float sign = i % 2 == 0 ? 1.0f : -1.0f;
        clip->samples[i * 2 + 0] = 0.5f * sign;
        clip->samples[i * 2 + 1] = 0.5f * sign;
    }
    const auto peak = [](const std::vector<float>& block)
    {
        float value = 0.0f;
        for (const float sample : block)
        {
            value = std::max(value, std::abs(sample));
        }
        return value;
    };

    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(params_for(clip, true));
    // Open, the voice plays as it is.
    CHECK(peak(audio.pull(core::audio::k_block_frames)) == doctest::Approx(0.5f));

    // Only quieter: half the gain once eased, and no jump on the way.
    audio.mixer->set_occlusion(voice, 0.5f, core::audio::k_open_cutoff);
    const std::vector<float> easing = audio.pull(core::audio::k_block_frames);
    CHECK(std::abs(easing[0]) > 0.49f);
    audio.pull(24000); // ten time constants
    CHECK(peak(audio.pull(core::audio::k_block_frames)) == doctest::Approx(0.25f).epsilon(0.01));

    // Muffled: a low-pass at 500 Hz takes the Nyquist tone down by far more than the gain.
    audio.mixer->set_occlusion(voice, 1.0f, 500.0f);
    audio.pull(24000); // ten time constants
    CHECK(peak(audio.pull(core::audio::k_block_frames)) < 0.05f);

    // Open again, it comes back.
    audio.mixer->set_occlusion(voice, 1.0f, core::audio::k_open_cutoff);
    audio.pull(24000); // ten time constants
    CHECK(peak(audio.pull(core::audio::k_block_frames)) == doctest::Approx(0.5f).epsilon(0.01));
}

namespace
{
    // A clip of @p frames frames whose frame f holds f / 100000 on both channels, so a sample names its frame.
    std::shared_ptr<core::audio_clip> make_ramp(std::uint32_t frames)
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = frames;
        clip->samples.resize(static_cast<std::size_t>(frames) * k_channels);
        for (std::size_t i = 0; i < frames; ++i)
        {
            clip->samples[i * 2 + 0] = static_cast<float>(i) / 100000.0f;
            clip->samples[i * 2 + 1] = static_cast<float>(i) / 100000.0f;
        }
        return clip;
    }

    float ramp_at(double frame)
    {
        return static_cast<float>(frame / 100000.0);
    }

    core::audio_play_params grouped(core::audio_concurrency_id group, float gain = 1.0f)
    {
        core::audio_play_params params = params_for(make_clip(4096), true);
        params.concurrency = group;
        params.gain = gain;
        return params;
    }
} // namespace

TEST_CASE("audio voices: a voice past the real count plays virtual instead of being dropped")
{
    fixture audio;
    audio.mixer->set_max_voices(2);
    core::audio_play_params loud = params_for(make_clip(4096), true);
    core::audio_play_params quiet = loud;
    quiet.gain = 0.25f;
    const core::audio_voice_id first = audio.mixer->play(loud);
    const core::audio_voice_id second = audio.mixer->play(loud);
    const core::audio_voice_id third = audio.mixer->play(quiet);
    REQUIRE(third.valid());
    CHECK(audio.mixer->is_playing(third));
    CHECK(audio.mixer->is_virtual(third));
    CHECK_FALSE(audio.mixer->is_virtual(first));
    CHECK_FALSE(audio.mixer->is_virtual(second));
    CHECK(audio.mixer->voice_counts().real == 2);
    CHECK(audio.mixer->voice_counts().virtualized == 1);

    // Only the two real voices are heard.
    const std::vector<float> block = audio.pull(4);
    CHECK(block[0] == doctest::Approx(k_left * 2.0f));

    // Hundreds of voices play, all but the budget virtual.
    for (int i = 0; i < 300; ++i)
    {
        CHECK(audio.mixer->play(quiet).valid());
    }
    audio.mixer->update(0.0);
    CHECK(audio.mixer->voice_counts().real == 2);
    CHECK(audio.mixer->voice_counts().virtualized == 301);
}

TEST_CASE("audio voices: a more important voice takes a real slot, and the one it took fades out over a block")
{
    fixture audio;
    audio.mixer->set_max_voices(1);
    core::audio_play_params quiet = params_for(make_clip(4096), true);
    quiet.gain = 0.5f;
    const core::audio_voice_id first = audio.mixer->play(quiet);
    audio.pull(core::audio::k_block_frames);

    core::audio_play_params loud = params_for(make_clip(4096), true);
    loud.priority = 255;
    const core::audio_voice_id second = audio.mixer->play(loud);
    CHECK(audio.mixer->is_virtual(first));
    CHECK_FALSE(audio.mixer->is_virtual(second));

    // The first fades out across the block while the second plays in full.
    const std::vector<float> fading = audio.pull(core::audio::k_block_frames);
    CHECK(fading[0] == doctest::Approx(k_left * (1.0f + 0.5f * 255.0f / 256.0f)));
    CHECK(fading[(core::audio::k_block_frames - 1) * 2] == doctest::Approx(k_left));
    CHECK(audio.pull(4)[0] == doctest::Approx(k_left));
}

TEST_CASE("audio voices: a virtual voice that becomes real resumes where its time has taken it")
{
    fixture audio;
    audio.mixer->set_max_voices(1);
    core::audio_play_params ramp = params_for(make_ramp(48000), true);
    ramp.gain = 0.5f;
    const core::audio_voice_id resumed = audio.mixer->play(ramp);
    audio.pull(512);

    // A louder voice takes the slot: the ramp keeps its place, 512 frames in, and moves on by time.
    const core::audio_voice_id loud = audio.mixer->play(params_for(make_clip(4096), true));
    REQUIRE(audio.mixer->is_virtual(resumed));
    audio.mixer->update(0.05);
    audio.pull(core::audio::k_block_frames);
    CHECK(audio.mixer->is_virtual(resumed));

    // Real again once the loud one stops, from 512 + 2400 frames, fading in over a block.
    audio.mixer->stop(loud);
    audio.mixer->update(0.0);
    CHECK_FALSE(audio.mixer->is_virtual(resumed));
    const std::vector<float> fading = audio.pull(core::audio::k_block_frames);
    CHECK(fading[0] == doctest::Approx(ramp_at(2912.0) * 0.5f / 256.0f));
    CHECK(fading[(core::audio::k_block_frames - 1) * 2] == doctest::Approx(ramp_at(2912.0 + 255.0) * 0.5f));
    CHECK(audio.pull(1)[0] == doctest::Approx(ramp_at(2912.0 + 256.0) * 0.5f));
}

TEST_CASE("audio voices: a virtual voice moves on by time at a time scale of 0 only when unscaled and not suspended")
{
    // The sample a ramp made virtual 512 frames in plays a block after it is real again, 0.05 s later.
    const auto resumed_at = [](bool unscaled, bool suspended)
    {
        fixture audio;
        audio.mixer->set_max_voices(1);
        core::audio_play_params ramp = params_for(make_ramp(48000), true);
        ramp.gain = 0.5f;
        ramp.unscaled = unscaled;
        const core::audio_voice_id resumed = audio.mixer->play(ramp);
        audio.pull(512);
        core::audio_play_params loud = params_for(make_clip(4096), true);
        loud.unscaled = true;
        const core::audio_voice_id louder = audio.mixer->play(loud);
        REQUIRE(audio.mixer->is_virtual(resumed));
        audio.mixer->set_time_scale(0.0f);
        audio.mixer->set_suspended(suspended);
        audio.mixer->update(0.05);
        audio.mixer->set_time_scale(1.0f);
        audio.mixer->set_suspended(false);
        audio.mixer->stop(louder);
        audio.mixer->update(0.0);
        REQUIRE_FALSE(audio.mixer->is_virtual(resumed));
        audio.pull(core::audio::k_block_frames);
        return audio.pull(1)[0];
    };
    CHECK(resumed_at(true, false) == doctest::Approx(ramp_at(2912.0 + 256.0) * 0.5f));
    CHECK(resumed_at(false, false) == doctest::Approx(ramp_at(512.0 + 256.0) * 0.5f));
    CHECK(resumed_at(true, true) == doctest::Approx(ramp_at(512.0 + 256.0) * 0.5f));
}

TEST_CASE(
    "audio voices: a voice starts at its start offset, and one past the end of a clip that does not loop is not played")
{
    fixture audio;
    core::audio_play_params params = params_for(make_ramp(48000));
    params.start_offset = 0.01;
    audio.mixer->play(params);
    CHECK(audio.pull(1)[0] == doctest::Approx(ramp_at(480.0)));

    params.start_offset = 2.0;
    CHECK_FALSE(audio.mixer->play(params).valid());
    params.loop = true;
    CHECK(audio.mixer->play(params).valid());
}

TEST_CASE("audio voices: a virtual voice that runs past its end without looping ends")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    mixer.set_max_voices(1);
    mixer.play(params_for(make_clip(48000), true));
    core::audio_play_params quiet = params_for(make_clip(4800));
    quiet.gain = 0.1f;
    const core::audio_voice_id voice = mixer.play(quiet);
    CHECK(mixer.is_virtual(voice));
    mixer.update(0.05);
    CHECK(mixer.is_playing(voice));
    mixer.update(0.06);
    CHECK_FALSE(mixer.is_playing(voice));
    mixer.quit();
}

TEST_CASE("audio voices: each stealing rule stops the voice it names, or refuses the new one")
{
    SUBCASE("oldest")
    {
        fixture audio;
        const core::audio_concurrency_id group =
            audio.mixer->define_concurrency("shots", {2, core::audio_limit_rule::steal_oldest});
        const core::audio_voice_id first = audio.mixer->play(grouped(group));
        const core::audio_voice_id second = audio.mixer->play(grouped(group));
        const core::audio_voice_id third = audio.mixer->play(grouped(group, 0.01f));
        CHECK_FALSE(audio.mixer->is_playing(first));
        CHECK(audio.mixer->is_playing(second));
        CHECK(audio.mixer->is_playing(third));
    }
    SUBCASE("quietest")
    {
        fixture audio;
        const core::audio_concurrency_id group =
            audio.mixer->define_concurrency("shots", {2, core::audio_limit_rule::steal_quietest});
        const core::audio_voice_id louder = audio.mixer->play(grouped(group, 0.5f));
        const core::audio_voice_id quieter = audio.mixer->play(grouped(group, 0.2f));
        CHECK_FALSE(audio.mixer->play(grouped(group, 0.1f)).valid());
        CHECK(audio.mixer->is_playing(quieter));
        const core::audio_voice_id newest = audio.mixer->play(grouped(group, 0.8f));
        CHECK(audio.mixer->is_playing(louder));
        CHECK_FALSE(audio.mixer->is_playing(quieter));
        CHECK(audio.mixer->is_playing(newest));
    }
    SUBCASE("farthest")
    {
        fixture audio;
        const core::audio::listener_token listener = audio.mixer->attach_listener();
        audio.mixer->set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
        const core::audio_concurrency_id group =
            audio.mixer->define_concurrency("steps", {2, core::audio_limit_rule::steal_farthest});
        const auto at = [group](float distance)
        {
            core::audio_play_params params = grouped(group);
            params.spatial = true;
            params.position = {distance, 0.0f, 0.0f};
            params.max_distance = 100.0f;
            return params;
        };
        const core::audio_voice_id near_voice = audio.mixer->play(at(5.0f));
        const core::audio_voice_id far_voice = audio.mixer->play(at(20.0f));
        CHECK_FALSE(audio.mixer->play(at(30.0f)).valid());
        const core::audio_voice_id newest = audio.mixer->play(at(10.0f));
        CHECK(audio.mixer->is_playing(near_voice));
        CHECK_FALSE(audio.mixer->is_playing(far_voice));
        CHECK(audio.mixer->is_playing(newest));
    }
    SUBCASE("lowest priority")
    {
        fixture audio;
        const core::audio_concurrency_id group =
            audio.mixer->define_concurrency("barks", {2, core::audio_limit_rule::steal_lowest_priority});
        const auto with = [group](std::uint8_t priority)
        {
            core::audio_play_params params = grouped(group);
            params.priority = priority;
            return params;
        };
        const core::audio_voice_id high = audio.mixer->play(with(100));
        const core::audio_voice_id low = audio.mixer->play(with(50));
        CHECK_FALSE(audio.mixer->play(with(10)).valid());
        const core::audio_voice_id newest = audio.mixer->play(with(80));
        CHECK(audio.mixer->is_playing(high));
        CHECK_FALSE(audio.mixer->is_playing(low));
        CHECK(audio.mixer->is_playing(newest));
    }
    SUBCASE("refuse")
    {
        fixture audio;
        const core::audio_concurrency_id group =
            audio.mixer->define_concurrency("ui", {1, core::audio_limit_rule::refuse});
        const core::audio_voice_id first = audio.mixer->play(grouped(group));
        CHECK_FALSE(audio.mixer->play(grouped(group)).valid());
        CHECK(audio.mixer->is_playing(first));
    }
}

TEST_CASE("audio voices: a group's limit and a clip's limit hold however many voices ask")
{
    fixture audio;
    const core::audio_concurrency_id group = audio.mixer->define_concurrency("impacts", {3, {}});
    CHECK(audio.mixer->find_concurrency("impacts") == group);
    CHECK(audio.mixer->define_concurrency("impacts", {4, {}}) == group);
    CHECK(audio.mixer->concurrency(group)->max_voices == 4);
    for (int i = 0; i < 10; ++i)
    {
        audio.mixer->play(grouped(group));
    }
    CHECK(audio.mixer->voice_counts().real == 4);

    const std::shared_ptr<core::audio_clip> clip = make_clip(4096);
    core::audio_play_params limited = params_for(clip, true);
    limited.clip_limit = 2;
    std::vector<core::audio_voice_id> voices;
    for (int i = 0; i < 5; ++i)
    {
        voices.push_back(audio.mixer->play(limited));
    }
    CHECK(audio.mixer->voice_counts().real == 6);
    CHECK_FALSE(audio.mixer->is_playing(voices[2]));
    CHECK(audio.mixer->is_playing(voices[3]));
    CHECK(audio.mixer->is_playing(voices[4]));
}

TEST_CASE("audio voices: the nearest spatial voices are the real ones, and the rest follow as the listener moves")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    mixer.set_max_voices(4);
    const core::audio::listener_token listener = mixer.attach_listener();
    mixer.set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    std::vector<core::audio_voice_id> voices;
    for (int i = 0; i < 20; ++i)
    {
        core::audio_play_params params = params_for(make_clip(4096), true);
        params.spatial = true;
        params.position = {static_cast<float>(i) * 5.0f, 0.0f, 0.0f};
        params.max_distance = 200.0f;
        voices.push_back(mixer.play(params));
    }
    mixer.update(0.01);
    for (int i = 0; i < 20; ++i)
    {
        CHECK(mixer.is_virtual(voices[static_cast<std::size_t>(i)]) == (i >= 4));
    }

    // At the far end the far voices are real, taking free slots while the near ones fade out of theirs.
    mixer.set_listener_transform(listener, {100.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    mixer.update(0.01);
    for (int i = 0; i < 20; ++i)
    {
        CHECK(mixer.is_virtual(voices[static_cast<std::size_t>(i)]) == (i < 16));
    }
    mixer.quit();
}

TEST_CASE("audio settings: the most voices mixed at once is a setting, within the mix's slots")
{
    fixture audio;
    CHECK(audio.mixer->max_voices() == core::audio::k_default_max_voices);
    core::audio_settings settings;
    settings.max_voices = 8;
    core::apply_settings(*audio.mixer, settings);
    CHECK(audio.mixer->max_voices() == 8);
    CHECK(core::capture_settings(*audio.mixer).max_voices == 8);
    CHECK(core::to_json(settings)["max_voices"] == 8);
    audio.mixer->set_max_voices(1000);
    CHECK(audio.mixer->max_voices() == core::audio::k_max_voices);
}

TEST_CASE("audio scheduling: a voice scheduled for a frame inside a block starts on that frame")
{
    fixture audio;
    audio.pull(100);
    CHECK(audio.mixer->mix_frame() == 100);
    core::audio_play_params params = params_for(make_clip(4096), true);
    params.start_frame = 300;
    const core::audio_voice_id voice = audio.mixer->play(params);
    CHECK(audio.mixer->is_playing(voice));

    // The block of frames 100 to 355: silent to frame 299, playing from 300.
    const std::vector<float> block = audio.pull(256);
    CHECK(block[199 * 2] == 0.0f);
    CHECK(block[200 * 2] == doctest::Approx(k_left));
    CHECK(block[200 * 2 + 1] == doctest::Approx(k_right));
    CHECK(audio.mixer->mix_frame() == 356);
}

TEST_CASE("audio scheduling: two voices scheduled for the same frame stay sample-aligned across their loops")
{
    // The same looping ramp twice, one of them inverted: in step, they cancel on every frame.
    const std::shared_ptr<core::audio_clip> ramp = make_ramp(1000);
    const auto residue = [&ramp](std::uint64_t second_start)
    {
        fixture audio;
        audio.pull(37);
        core::audio_play_params first = params_for(ramp, true);
        first.start_frame = 141;
        core::audio_play_params second = first;
        second.gain = -1.0f;
        second.start_frame = second_start;
        audio.mixer->play(first);
        audio.mixer->update(0.0);
        audio.pull(53);
        audio.mixer->play(second);
        float largest = 0.0f;
        for (int i = 0; i < 20; ++i)
        {
            for (const float sample : audio.pull(256))
            {
                largest = std::max(largest, std::abs(sample));
            }
        }
        return largest;
    };
    CHECK(residue(141) == 0.0f);
    CHECK(residue(142) > 0.0f);
}

TEST_CASE("audio scheduling: a stop frame ends a voice on that frame")
{
    fixture audio;
    const core::audio_voice_id voice = audio.mixer->play(params_for(make_clip(4096), true));
    audio.pull(256);
    audio.mixer->set_stop_frame(voice, audio.mixer->mix_frame() + 50);
    const std::vector<float> block = audio.pull(256);
    CHECK(block[49 * 2] == doctest::Approx(k_left));
    CHECK(block[50 * 2] == 0.0f);
    CHECK_FALSE(audio.mixer->is_playing(voice));

    // A stop frame given at play ends it there too, and a virtual voice ends past its own.
    core::audio_play_params params = params_for(make_clip(4096), true);
    params.stop_frame = audio.mixer->mix_frame() + 10;
    const core::audio_voice_id short_voice = audio.mixer->play(params);
    const std::vector<float> next = audio.pull(256);
    CHECK(next[9 * 2] == doctest::Approx(k_left));
    CHECK(next[10 * 2] == 0.0f);
    CHECK_FALSE(audio.mixer->is_playing(short_voice));
}

TEST_CASE("audio scheduling: a virtual voice holds its place until its start frame")
{
    core::audio mixer{nullptr, nullptr};
    mixer.init();
    mixer.set_max_voices(1);
    mixer.play(params_for(make_clip(48000), true));
    core::audio_play_params quiet = params_for(make_clip(4800));
    quiet.gain = 0.1f;
    quiet.start_frame = 48000; // a second in
    const core::audio_voice_id voice = mixer.play(quiet);
    REQUIRE(mixer.is_virtual(voice));
    // Half a second: not started, so its tenth of a second of clip has not played.
    for (int i = 0; i < 10; ++i)
    {
        mixer.update(0.05);
    }
    CHECK(mixer.is_playing(voice));
    // Past its start, it plays its tenth of a second and ends.
    for (int i = 0; i < 14; ++i)
    {
        mixer.update(0.05);
    }
    CHECK_FALSE(mixer.is_playing(voice));
    mixer.quit();
}
