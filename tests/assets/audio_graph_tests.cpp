// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <assets/audio_graph.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/math/constants.hpp>

// Audio graphs read, compiled and run: an instance rendered block by block,
// and a graph voice through a mixer whose stand-in device the test pulls.
namespace
{
    constexpr float k_rate = static_cast<float>(core::audio::k_mixer_sample_rate);
    constexpr std::size_t k_block = core::audio::k_block_frames;

    std::string graph_of(const std::string& nodes)
    {
        return R"({ "format": "alphaengine.audio_graph", "version": 1, "nodes": [ )" + nodes + " ] }";
    }

    std::shared_ptr<const core::audio_graph_program> program_of(const std::string& nodes)
    {
        std::string error;
        std::optional<core::audio_graph_program> program =
            assets::load_audio_graph_program(graph_of(nodes), "test.audiograph.json", error);
        REQUIRE_MESSAGE(program.has_value(), error);
        return std::make_shared<const core::audio_graph_program>(std::move(*program));
    }

    std::string refusal(const std::string& nodes)
    {
        std::string error;
        CHECK_FALSE(assets::load_audio_graph_program(graph_of(nodes), "test.audiograph.json", error).has_value());
        return error;
    }

    // @p seconds of an instance's left channel, rendered a block at a time, @p before each block.
    template<typename Before>
    std::vector<float> render(core::audio_graph_instance& instance, double seconds, Before before)
    {
        std::vector<float> left;
        std::vector<float> l(k_block);
        std::vector<float> r(k_block);
        const auto frames = static_cast<std::size_t>(seconds * static_cast<double>(k_rate));
        for (std::size_t done = 0; done < frames; done += k_block)
        {
            before(done);
            instance.render(l.data(), r.data(), k_block, k_rate);
            left.insert(left.end(), l.begin(), l.end());
        }
        return left;
    }

    std::vector<float> render(core::audio_graph_instance& instance, double seconds)
    {
        return render(instance, seconds, [](std::size_t) {});
    }

    // The frequency of @p samples, from their rising zero crossings.
    float frequency_of(const std::vector<float>& samples, std::size_t stride = 1)
    {
        std::size_t first = 0;
        std::size_t last = 0;
        std::size_t crossings = 0;
        for (std::size_t i = 1; i < samples.size() / stride; ++i)
        {
            if (samples[(i - 1) * stride] < 0.0f && samples[i * stride] >= 0.0f)
            {
                first = crossings == 0 ? i : first;
                last = i;
                ++crossings;
            }
        }
        REQUIRE(crossings > 2);
        return static_cast<float>(crossings - 1) * k_rate / static_cast<float>(last - first);
    }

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
} // namespace

TEST_CASE("audio graph: a file reads into its nodes, inputs and settings")
{
    std::string error;
    const std::optional<assets::audio_graph> graph = assets::parse_audio_graph(graph_of(R"(
        { "id": "level", "type": "parameter", "name": "level", "default": 0.25, "min": 0, "max": 2,
          "editor": { "x": 10 } },
        { "id": "tone", "type": "sine", "inputs": { "frequency": 220, "amplitude": { "from": "level" } } },
        { "id": "hit", "type": "clip", "clip": "audio/hit.ogg", "loop": true, "autoplay": true },
        { "id": "out", "type": "output", "inputs": { "left": { "from": "tone" },
          "right": { "from": "hit", "output": "right" } } })"),
                                                                               "test",
                                                                               error);
    REQUIRE_MESSAGE(graph.has_value(), error);
    REQUIRE(graph->nodes.size() == 4);
    CHECK(graph->nodes[0].name == "level");
    CHECK(graph->nodes[0].initial == doctest::Approx(0.25f));
    CHECK(graph->nodes[0].max == doctest::Approx(2.0f));
    CHECK(graph->nodes[1].inputs.at("frequency").constant == doctest::Approx(220.0f));
    CHECK(graph->nodes[1].inputs.at("amplitude").from == "level");
    CHECK(graph->nodes[2].name == "audio/hit.ogg");
    CHECK(graph->nodes[2].loop);
    CHECK(graph->nodes[3].inputs.at("right").output == "right");

    std::string message;
    const std::optional<core::audio_graph_program> program = assets::compile_audio_graph(*graph, message);
    REQUIRE_MESSAGE(program.has_value(), message);
    CHECK(program->stereo);
    CHECK(program->parameter_index("level") == 0);
    CHECK(program->parameters[0].initial == doctest::Approx(0.25f));
    CHECK(program->clips == std::vector<std::string>{"audio/hit.ogg"});
    // The parameter's step runs before the sine that reads it.
    REQUIRE(program->steps.size() == 3);
    CHECK(program->steps[0].op == core::audio_graph_op::parameter);
    CHECK(program->steps[1].op == core::audio_graph_op::sine);
    CHECK(assets::is_audio_graph_path("sounds/Wind.AUDIOGRAPH.json"));
}

TEST_CASE("audio graph: a graph that is not one, or does not compile, names the node at fault")
{
    const std::string out = R"({ "id": "out", "type": "output", "inputs": { "in": 0 } })";
    CHECK(refusal(R"({ "id": "a", "type": "theremin" }, )" + out).find("'a' has the unknown type") !=
          std::string::npos);
    CHECK(refusal(R"({ "id": "a", "type": "sine", "inputs": { "pitch": 1 } }, )" + out)
              .find("'a' has no input 'pitch'") != std::string::npos);
    CHECK(refusal(R"({ "id": "a", "type": "sine", "inputs": { "frequency": { "from": "b" } } }, )" + out)
              .find("reads 'b', which is not a node") != std::string::npos);
    CHECK(refusal(R"({ "id": "a", "type": "sine" }, { "id": "b", "type": "gain", "inputs": { "in": { "from": "a",
        "output": "left" } } }, )" +
                  out)
              .find("'b'") != std::string::npos);
    CHECK(refusal(R"({ "id": "a", "type": "sine" })").find("no output node") != std::string::npos);
    CHECK(refusal(
              R"({ "id": "p", "type": "parameter", "name": "x" }, { "id": "q", "type": "parameter", "name": "x" }, )" +
              out)
              .find("'q' names the parameter 'x'") != std::string::npos);
    CHECK(refusal(R"({ "id": "a", "type": "sine" }, { "id": "a", "type": "noise" }, )" + out).find("two nodes") !=
          std::string::npos);
    // A cycle that passes through no delay is refused, naming a node in it.
    const std::string cycle = refusal(R"(
        { "id": "a", "type": "add", "inputs": { "a": { "from": "b" } } },
        { "id": "b", "type": "gain", "inputs": { "in": { "from": "a" } } },
        { "id": "out", "type": "output", "inputs": { "in": { "from": "a" } } })");
    CHECK(cycle.find("is in a cycle that passes through no delay") != std::string::npos);
    CHECK((cycle.find("'a'") != std::string::npos || cycle.find("'b'") != std::string::npos));
}

TEST_CASE("audio graph: a cycle through a delay compiles and feeds back what the delay held")
{
    // A pulse, then echoes a tenth of a second apart, each half the one before.
    const auto program = program_of(R"(
        { "id": "hit", "type": "trigger", "name": "hit" },
        { "id": "sum", "type": "add", "inputs": { "a": { "from": "hit" }, "b": { "from": "fed" } } },
        { "id": "echo", "type": "delay", "max_time": 0.5, "inputs": { "in": { "from": "sum" }, "time": 0.1 } },
        { "id": "fed", "type": "gain", "inputs": { "in": { "from": "echo" }, "gain": 0.5 } },
        { "id": "out", "type": "output", "inputs": { "in": { "from": "sum" } } })");
    core::audio_graph_instance instance{program, {}, 1};
    instance.fire(0);
    const std::vector<float> out = render(instance, 0.35);
    CHECK(out[0] == doctest::Approx(1.0f));
    CHECK(out[1] == 0.0f);
    CHECK(out[4800] == doctest::Approx(0.5f));
    CHECK(out[9600] == doctest::Approx(0.25f));
    CHECK(out[14400] == doctest::Approx(0.125f));
    CHECK(out[4801] == 0.0f);
}

TEST_CASE("audio graph: an envelope's output follows its stages")
{
    const auto program = program_of(R"(
        { "id": "go", "type": "trigger", "name": "go" },
        { "id": "env", "type": "envelope", "inputs": { "trigger": { "from": "go" }, "attack": 0.1, "decay": 0.1,
          "sustain": 0.5, "release_time": 0.1, "hold": 0.2 } },
        { "id": "out", "type": "output", "inputs": { "in": { "from": "env" } } })");
    core::audio_graph_instance instance{program, {}, 1};
    CHECK(render(instance, 0.05).back() == 0.0f); // idle until triggered
    instance.fire(0);
    const std::vector<float> out = render(instance, 0.7);
    const auto at = [&out](double seconds) { return out[static_cast<std::size_t>(seconds * k_rate)]; };
    CHECK(at(0.05) == doctest::Approx(0.5f).epsilon(0.01));  // half way up the attack
    CHECK(at(0.1) == doctest::Approx(1.0f).epsilon(0.01));   // its peak
    CHECK(at(0.15) == doctest::Approx(0.75f).epsilon(0.01)); // half way down the decay
    CHECK(at(0.3) == doctest::Approx(0.5f));                 // held at the sustain
    CHECK(at(0.45) == doctest::Approx(0.25f).epsilon(0.01)); // half way through the release, after the hold
    CHECK(at(0.6) == 0.0f);
}

TEST_CASE("audio graph: the nodes compute what they say")
{
    // A parameter ramps to its new value across a block; a random value holds until triggered; a timer pulses.
    const auto program = program_of(R"(
        { "id": "p", "type": "parameter", "name": "p", "default": 0, "min": 0, "max": 10 },
        { "id": "m", "type": "map_range", "inputs": { "in": { "from": "p" }, "in_max": 10, "out_min": 100,
          "out_max": 200 } },
        { "id": "c", "type": "clamp", "inputs": { "in": { "from": "m" }, "min": 120, "max": 150 } },
        { "id": "out", "type": "output", "inputs": { "left": { "from": "c" }, "right": { "from": "m" } } })");
    core::audio_graph_instance instance{program, {}, 1};
    std::vector<float> l(k_block);
    std::vector<float> r(k_block);
    instance.render(l.data(), r.data(), k_block, k_rate);
    CHECK(r.back() == doctest::Approx(100.0f));
    CHECK(l.back() == doctest::Approx(120.0f));
    instance.set_parameter(0, 5.0f);
    instance.render(l.data(), r.data(), k_block, k_rate);
    CHECK(r[k_block / 2 - 1] == doctest::Approx(125.0f));
    CHECK(r.back() == doctest::Approx(150.0f));
    instance.set_parameter(0, 99.0f); // clamped to its range
    CHECK(instance.parameter(0) == 10.0f);

    const auto timed = program_of(R"(
        { "id": "tick", "type": "timer", "inputs": { "interval": 0.01 } },
        { "id": "pick", "type": "random", "inputs": { "trigger": { "from": "tick" }, "min": 2, "max": 3 } },
        { "id": "out", "type": "output", "inputs": { "left": { "from": "tick" }, "right": { "from": "pick" } } })");
    core::audio_graph_instance clock{timed, {}, 7};
    std::size_t pulses = 0;
    std::size_t changes = 0;
    float last = -1.0f;
    for (int block = 0; block < 187; ++block)
    {
        clock.render(l.data(), r.data(), k_block, k_rate);
        for (std::size_t i = 0; i < k_block; ++i)
        {
            pulses += l[i] > 0.5f ? 1 : 0;
            CHECK(r[i] >= 2.0f);
            CHECK(r[i] < 3.0f);
            changes += r[i] != last ? 1 : 0;
            last = r[i];
        }
    }
    // A second's worth: a hundred pulses, each drawing a new value.
    CHECK(pulses == 99);
    CHECK(changes == 100);
}

TEST_CASE("audio graph: a 440 Hz sine node plays 440 Hz through the mixer, and its parameters reach it")
{
    auto output = std::make_unique<fake_output>();
    const std::shared_ptr<core::audio_output::render_function> device = output->m_render;
    core::audio mixer{std::move(output), nullptr};
    mixer.init();
    const auto program = program_of(R"(
        { "id": "level", "type": "parameter", "name": "level", "default": 0.5 },
        { "id": "tone", "type": "sine", "inputs": { "frequency": 440, "amplitude": { "from": "level" } } },
        { "id": "out", "type": "output", "inputs": { "in": { "from": "tone" } } })");
    core::audio_play_params params;
    params.graph =
        std::make_shared<core::audio_graph_instance>(program, std::vector<std::shared_ptr<core::audio_clip>>{}, 1);
    const core::audio_voice_id voice = mixer.play(params);
    REQUIRE(voice.valid());
    mixer.update(0.0);
    std::vector<float> block(48000 * 2);
    (*device)(block.data(), 48000);
    CHECK(frequency_of(block, 2) == doctest::Approx(440.0f).epsilon(0.002));
    float peak = 0.0f;
    for (const float sample : block)
    {
        peak = std::max(peak, std::abs(sample));
    }
    CHECK(peak == doctest::Approx(0.5f).epsilon(0.01));

    // A parameter set from the main thread reaches the mix; a graph voice plays until stopped.
    mixer.set_graph_parameter(voice, 0, 0.1f);
    mixer.update(0.0);
    (*device)(block.data(), 4800);
    peak = 0.0f;
    for (std::size_t i = 2 * 1024; i < 4800 * 2; ++i)
    {
        peak = std::max(peak, std::abs(block[i]));
    }
    CHECK(peak == doctest::Approx(0.1f).epsilon(0.02));
    CHECK(mixer.is_playing(voice));
    mixer.stop(voice);
    mixer.update(0.0);
    (*device)(block.data(), 512);
    mixer.update(0.0);
    CHECK_FALSE(mixer.is_playing(voice));
    mixer.quit();
}

TEST_CASE("audio graph: an unscaled graph voice plays while the game's time scale is 0 and a scaled one is silent")
{
    auto output = std::make_unique<fake_output>();
    const std::shared_ptr<core::audio_output::render_function> device = output->m_render;
    core::audio mixer{std::move(output), nullptr};
    mixer.init();
    const auto program = program_of(R"(
        { "id": "tone", "type": "sine", "inputs": { "frequency": 440, "amplitude": 0.5 } },
        { "id": "out", "type": "output", "inputs": { "in": { "from": "tone" } } })");
    const auto peak_of = [&](bool unscaled)
    {
        core::audio_play_params params;
        params.graph =
            std::make_shared<core::audio_graph_instance>(program, std::vector<std::shared_ptr<core::audio_clip>>{}, 1);
        params.unscaled = unscaled;
        const core::audio_voice_id voice = mixer.play(params);
        mixer.update(0.0);
        std::vector<float> block(4800 * 2);
        (*device)(block.data(), 4800);
        float peak = 0.0f;
        for (const float sample : block)
        {
            peak = std::max(peak, std::abs(sample));
        }
        CHECK(mixer.is_playing(voice));
        mixer.stop(voice);
        mixer.update(0.0);
        (*device)(block.data(), 512);
        mixer.update(0.0);
        return peak;
    };
    mixer.set_time_scale(0.0f);
    mixer.update(0.0);
    CHECK(peak_of(true) == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(peak_of(false) == 0.0f);
    mixer.quit();
}

TEST_CASE("audio graph: a spatial graph voice is shifted by Doppler and shaped by its cone as a clip voice is")
{
    const auto heard = [](float speed_towards, bool facing_away)
    {
        auto output = std::make_unique<fake_output>();
        const std::shared_ptr<core::audio_output::render_function> device = output->m_render;
        core::audio mixer{std::move(output), nullptr};
        mixer.init();
        const core::audio::listener_token listener = mixer.attach_listener();
        mixer.set_listener_transform(listener, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
        const auto program = program_of(R"(
            { "id": "tone", "type": "sine", "inputs": { "frequency": 1000, "amplitude": 0.5 } },
            { "id": "out", "type": "output", "inputs": { "in": { "from": "tone" } } })");
        core::audio_play_params params;
        params.graph =
            std::make_shared<core::audio_graph_instance>(program, std::vector<std::shared_ptr<core::audio_clip>>{}, 1);
        params.spatial = true;
        params.position = {0.0f, 50.0f, 0.0f};
        params.min_distance = 100.0f;
        params.max_distance = 200.0f;
        params.velocity = {0.0f, -speed_towards, 0.0f};
        params.shape.doppler = 1.0f;
        params.shape.cone.inner_angle = core::math::half_pi;
        params.shape.cone.outer_angle = core::math::pi;
        params.shape.cone.outer_gain = 0.25f;
        params.direction = {0.0f, facing_away ? 1.0f : -1.0f, 0.0f};
        const core::audio_voice_id voice = mixer.play(params);
        const float rate = mixer.doppler_rate(voice);
        mixer.update(0.0);
        std::vector<float> block(48000 * 2);
        (*device)(block.data(), 48000);
        float peak = 0.0f;
        for (std::size_t i = 2 * 4800; i < block.size(); ++i)
        {
            peak = std::max(peak, std::abs(block[i]));
        }
        mixer.quit();
        return std::tuple{frequency_of(block, 2), rate, peak};
    };
    const auto [approaching, approaching_rate, approaching_peak] = heard(34.3f, false);
    const auto [receding, receding_rate, receding_peak] = heard(-34.3f, false);
    const auto [still, still_rate, still_peak] = heard(0.0f, false);
    const auto [away, away_rate, away_peak] = heard(0.0f, true);
    CHECK(still_rate == 1.0f);
    CHECK(still == doctest::Approx(1000.0f).epsilon(0.002));
    CHECK(approaching_rate == doctest::Approx(343.0f / (343.0f - 34.3f)));
    CHECK(approaching == doctest::Approx(1000.0f * approaching_rate).epsilon(0.003));
    CHECK(receding == doctest::Approx(1000.0f * receding_rate).epsilon(0.003));
    CHECK(away == doctest::Approx(1000.0f).epsilon(0.002));
    CHECK(away_peak == doctest::Approx(0.25f * still_peak).epsilon(0.05));
    CHECK(approaching_peak == doctest::Approx(still_peak).epsilon(0.05));
    (void)receding_peak;
    (void)away_rate;
}

TEST_CASE("audio graph: a clip node plays its clip from the start on each trigger")
{
    auto clip = std::make_shared<core::audio_clip>();
    clip->frame_count = 100;
    clip->samples.assign(200, 0.25f);
    const auto program = program_of(R"(
        { "id": "go", "type": "trigger", "name": "go" },
        { "id": "hit", "type": "clip", "clip": "hit.ogg", "inputs": { "trigger": { "from": "go" } } },
        { "id": "out", "type": "output", "inputs": { "left": { "from": "hit", "output": "left" },
          "right": { "from": "hit", "output": "right" } } })");
    core::audio_graph_instance instance{program, {clip}, 1};
    std::vector<float> l(k_block);
    std::vector<float> r(k_block);
    instance.render(l.data(), r.data(), k_block, k_rate);
    CHECK(l[0] == 0.0f);
    instance.fire(0);
    instance.render(l.data(), r.data(), k_block, k_rate);
    CHECK(l[0] == doctest::Approx(0.25f));
    CHECK(r[99] == doctest::Approx(0.25f));
    CHECK(l[100] == 0.0f);
}
