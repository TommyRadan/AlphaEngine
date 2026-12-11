// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/audio_encode.hpp>
#include <assets/sound_container.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/os/os.hpp>
#include <runtime/sound_player.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A random node of @p count clip children.
    assets::sound_node random_of(std::size_t count, std::uint32_t avoid_repeat, bool shuffle)
    {
        assets::sound_node node;
        node.type = assets::sound_node_type::random;
        node.avoid_repeat = avoid_repeat;
        node.shuffle = shuffle;
        for (std::size_t i = 0; i < count; ++i)
        {
            assets::sound_node clip;
            clip.clip = "clip_" + std::to_string(i);
            node.children.push_back(clip);
        }
        return node;
    }

    // Writes an Ogg Vorbis clip of @p seconds of a quiet tone to @p path.
    void write_clip(const std::filesystem::path& path, double seconds)
    {
        assets::pcm_audio tone;
        tone.channels = 1;
        tone.sample_rate = 48000;
        tone.samples.assign(static_cast<std::size_t>(seconds * 48000.0), 0.1f);
        std::string error;
        const std::vector<std::byte> bytes = assets::encode_ogg_vorbis(tone, 0.2f, error);
        REQUIRE_MESSAGE(!bytes.empty(), error);
        REQUIRE(core::os::write_file(path, bytes.data(), bytes.size()));
    }

    // A container read from @p text.
    std::shared_ptr<const assets::sound_container> container_of(const std::string& text)
    {
        std::string error;
        std::optional<assets::sound_container> parsed = assets::parse_sound_container(text, "test", error);
        REQUIRE_MESSAGE(parsed.has_value(), error);
        return std::make_shared<const assets::sound_container>(std::move(*parsed));
    }

    // A mixer with no device, which the hand-over advances, and a player over it reading clips from a directory.
    struct fixture
    {
        fixture()
        {
            mixer.init();
            write_clip(directory.path() / "short.ogg", 0.1);
            write_clip(directory.path() / "long.ogg", 0.3);
        }

        ~fixture()
        {
            player.reset();
            mixer.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        // Advances the player and the mixer by @p seconds in steps of a hundredth.
        void run(double seconds)
        {
            const auto steps = static_cast<int>(std::lround(seconds * 100.0));
            for (int step = 0; step < steps; ++step)
            {
                player->update(0.01);
                mixer.update(0.01);
            }
        }

        tests::temporary_directory directory;
        core::audio mixer{nullptr, nullptr};
        std::unique_ptr<runtime::sound_player> player = std::make_unique<runtime::sound_player>(
            mixer,
            [this](const std::string& reference)
            { return core::os::path_to_utf8(directory.path() / core::os::utf8_path(reference)); });
    };
} // namespace

TEST_CASE("sound selection: a seeded random container never repeats within its window")
{
    for (const bool shuffle : {false, true})
    {
        const assets::sound_node node = random_of(5, 3, shuffle);
        runtime::sound_selection selection{42};
        std::vector<std::size_t> played;
        for (int i = 0; i < 400; ++i)
        {
            played.push_back(selection.choose_random(node));
        }
        for (std::size_t i = 0; i < played.size(); ++i)
        {
            for (std::size_t back = 1; back <= 3 && back <= i; ++back)
            {
                CHECK(played[i] != played[i - back]);
            }
        }
        // Every child plays, and the same seed makes the same choices.
        for (std::size_t child = 0; child < 5; ++child)
        {
            CHECK(std::find(played.begin(), played.end(), child) != played.end());
        }
        runtime::sound_selection again{42};
        for (int i = 0; i < 400; ++i)
        {
            CHECK(again.choose_random(node) == played[static_cast<std::size_t>(i)]);
        }
    }
}

TEST_CASE("sound selection: a shuffled container plays every child once a round, and weights favour a child")
{
    const assets::sound_node shuffled = random_of(4, 0, true);
    runtime::sound_selection selection{7};
    for (int round = 0; round < 10; ++round)
    {
        std::vector<std::size_t> seen;
        for (int i = 0; i < 4; ++i)
        {
            seen.push_back(selection.choose_random(shuffled));
        }
        std::sort(seen.begin(), seen.end());
        CHECK(seen == std::vector<std::size_t>{0, 1, 2, 3});
    }

    assets::sound_node weighted = random_of(2, 0, false);
    weighted.children[1].weight = 9.0f;
    std::size_t heavy = 0;
    for (int i = 0; i < 1000; ++i)
    {
        heavy += selection.choose_random(weighted);
    }
    CHECK(heavy > 820);
    CHECK(heavy < 980);
}

TEST_CASE("sound selection: a sequence steps in order, and a switch plays the child for its value")
{
    assets::sound_node sequence = random_of(3, 0, false);
    sequence.type = assets::sound_node_type::sequence;
    runtime::sound_selection selection;
    for (const std::size_t expected : {0u, 1u, 2u, 0u, 1u})
    {
        CHECK(selection.next_in_sequence(sequence) == expected);
    }

    assets::sound_node switched = random_of(3, 0, false);
    switched.type = assets::sound_node_type::switched;
    switched.children[0].case_value = "stone";
    switched.children[1].case_value = "grass";
    switched.children[2].case_value = "metal";
    CHECK(runtime::sound_selection::choose_case(switched, "grass") == std::optional<std::size_t>{1});
    CHECK(runtime::sound_selection::choose_case(switched, "metal") == std::optional<std::size_t>{2});
    CHECK_FALSE(runtime::sound_selection::choose_case(switched, "water").has_value());
    switched.default_case = "stone";
    CHECK(runtime::sound_selection::choose_case(switched, "water") == std::optional<std::size_t>{0});
    CHECK(runtime::sound_selection::choose_case(switched, "") == std::optional<std::size_t>{0});
}

TEST_CASE("sound player: an instance plays its clips, and ends once they do")
{
    fixture audio;
    const auto sound = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "random", "children": [ { "type": "clip", "clip": "short.ogg" } ] } })");
    const runtime::sound_instance_id id = audio.player->play(sound, {});
    REQUIRE(id.valid());
    CHECK(audio.player->is_playing(id));
    CHECK(audio.player->voices(id).size() == 1);
    audio.run(0.2);
    CHECK_FALSE(audio.player->is_playing(id));
    CHECK(audio.player->instance_count() == 0);
}

TEST_CASE("sound player: a switch plays the child for the instance's or the global value, else its default")
{
    fixture audio;
    const auto sound = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "switch", "switch": "surface", "children": [
            { "type": "clip", "case": "stone", "clip": "short.ogg" },
            { "type": "clip", "case": "grass", "clip": "long.ogg" } ] } })");
    // No value and no default: nothing plays.
    CHECK_FALSE(audio.player->play(sound, {}).valid());

    // Globally grass, the long clip, still playing after the short one would have ended.
    audio.player->set_global_switch("surface", "grass");
    const runtime::sound_instance_id grass = audio.player->play(sound, {});
    REQUIRE(grass.valid());
    // The instance's own value overrides the global one: stone, the short clip.
    runtime::sound_controls controls;
    controls.switches["surface"] = "stone";
    const runtime::sound_instance_id stone = audio.player->play(sound, {}, controls);
    REQUIRE(stone.valid());
    audio.run(0.2);
    CHECK(audio.player->is_playing(grass));
    CHECK_FALSE(audio.player->is_playing(stone));
}

TEST_CASE("sound player: a blend plays every child at once, and a delay and a chain start voices in turn")
{
    fixture audio;
    const auto blend = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "blend", "parameter": "speed", "children": [
            { "type": "clip", "clip": "long.ogg", "loop": true, "range": [0, 50] },
            { "type": "clip", "clip": "long.ogg", "loop": true, "range": [40, 100] } ] } })");
    runtime::sound_controls controls;
    controls.parameters["speed"] = 45.0f;
    const runtime::sound_instance_id engine = audio.player->play(blend, {}, controls);
    REQUIRE(engine.valid());
    CHECK(audio.player->voices(engine).size() == 2);
    CHECK(audio.player->parameter(engine, "speed") == 45.0f);
    audio.player->set_parameter(engine, "speed", 80.0f);
    audio.run(0.5);
    CHECK(audio.player->is_playing(engine));
    audio.player->stop(engine);
    CHECK_FALSE(audio.player->is_playing(engine));

    const auto delayed = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "clip", "clip": "short.ogg", "delay": 0.1 } })");
    const runtime::sound_instance_id late = audio.player->play(delayed, {});
    REQUIRE(late.valid());
    CHECK(audio.player->voices(late).empty());
    CHECK(audio.player->is_playing(late));
    audio.run(0.12);
    CHECK(audio.player->voices(late).size() == 1);

    // Two short clips chained a tenth of a second apart: the second starts after the first ends and the gap.
    const auto chain = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "sequence", "mode": "chain", "gap": 0.1, "children": [
            { "type": "clip", "clip": "short.ogg" }, { "type": "clip", "clip": "short.ogg" } ] } })");
    const runtime::sound_instance_id chained = audio.player->play(chain, {});
    REQUIRE(chained.valid());
    CHECK(audio.player->voices(chained).size() == 1);
    audio.run(0.15);
    CHECK(audio.player->voices(chained).empty());
    CHECK(audio.player->is_playing(chained));
    audio.run(0.1);
    CHECK(audio.player->voices(chained).size() == 1);
    audio.run(0.2);
    CHECK_FALSE(audio.player->is_playing(chained));
}

TEST_CASE("sound player: an unscaled instance's delay and chain run on real time at a time scale of 0, and not while "
          "suspended")
{
    fixture audio;
    audio.mixer.set_time_scale(0.0f);
    const auto delayed = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "clip", "clip": "short.ogg", "delay": 0.1 } })");
    core::audio_play_params unscaled;
    unscaled.unscaled = true;
    const runtime::sound_instance_id late = audio.player->play(delayed, unscaled);
    const runtime::sound_instance_id held = audio.player->play(delayed, {});
    REQUIRE(late.valid());
    REQUIRE(held.valid());
    audio.run(0.12);
    CHECK(audio.player->voices(late).size() == 1);
    CHECK(audio.player->voices(held).empty());

    // The first clip ends and the gap runs out on real time, so the second starts.
    const auto chain = container_of(R"({ "format": "alphaengine.sound", "version": 1, "root":
        { "type": "sequence", "mode": "chain", "gap": 0.1, "children": [
            { "type": "clip", "clip": "short.ogg" }, { "type": "clip", "clip": "short.ogg" } ] } })");
    const runtime::sound_instance_id chained = audio.player->play(chain, unscaled);
    REQUIRE(chained.valid());
    audio.run(0.15);
    CHECK(audio.player->voices(chained).empty());
    audio.run(0.1);
    CHECK(audio.player->voices(chained).size() == 1);

    // Suspended, even an unscaled delay stands still.
    audio.mixer.set_suspended(true);
    const runtime::sound_instance_id suspended = audio.player->play(delayed, unscaled);
    audio.run(0.2);
    CHECK(audio.player->voices(suspended).empty());
    audio.mixer.set_suspended(false);
    audio.run(0.12);
    CHECK(audio.player->voices(suspended).size() == 1);
}

TEST_CASE("sound player: an audio graph loads once while held, and each instance plays its clips")
{
    fixture audio;
    const std::string graph = R"({ "format": "alphaengine.audio_graph", "version": 1, "nodes": [
        { "id": "hit", "type": "clip", "clip": "short.ogg", "autoplay": true },
        { "id": "out", "type": "output", "inputs": { "left": { "from": "hit", "output": "left" },
          "right": { "from": "hit", "output": "right" } } } ] })";
    REQUIRE(core::os::write_file(audio.directory.path() / "hit.audiograph.json", graph.data(), graph.size()));
    const std::shared_ptr<const core::audio_graph_program> program = audio.player->load_graph("hit.audiograph.json");
    REQUIRE(program != nullptr);
    CHECK(program->clips == std::vector<std::string>{"short.ogg"});
    CHECK(audio.player->load_graph("hit.audiograph.json") == program);

    const std::shared_ptr<core::audio_graph_instance> instance = audio.player->instantiate_graph(program);
    REQUIRE(instance != nullptr);
    std::vector<float> left(core::audio_graph_instance::k_block_frames);
    std::vector<float> right(core::audio_graph_instance::k_block_frames);
    instance->render(left.data(), right.data(), left.size(), 48000.0f);
    CHECK(std::abs(left[100]) > 0.01f);

    // A graph that does not compile loads as nothing.
    const std::string broken = R"({ "format": "alphaengine.audio_graph", "version": 1, "nodes": [] })";
    REQUIRE(core::os::write_file(audio.directory.path() / "broken.audiograph.json", broken.data(), broken.size()));
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(audio.player->load_graph("broken.audiograph.json") == nullptr);
}
