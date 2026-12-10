// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_convolution.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;
    using runtime::audio_reverb_zone_component;
    using runtime::reverb_preset;
    using runtime::reverb_zone_shape;

    audio_reverb_zone_component box_zone(math::vec3 half_extents, float blend, reverb_preset preset)
    {
        audio_reverb_zone_component::config settings;
        settings.shape = reverb_zone_shape::box;
        settings.half_extents = half_extents;
        settings.blend_distance = blend;
        settings.preset = preset;
        return audio_reverb_zone_component{settings};
    }

    // An engine that is not brought up, with its scenes, which hand their components the engine's mixer.
    struct zone_fixture
    {
        zone_fixture()
        {
            engine.scenes->init();
        }

        ~zone_fixture()
        {
            engine.scenes->quit();
        }

        zone_fixture(const zone_fixture&) = delete;
        zone_fixture& operator=(const zone_fixture&) = delete;

        runtime::scene& scene()
        {
            return engine.scenes->persistent_scene();
        }

        void frame()
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
        }

        runtime::engine engine{runtime::engine_settings{}};
    };
} // namespace

TEST_CASE("audio reverb zone: the presets differ, and a custom zone gives its own settings")
{
    const runtime::reverb_settings room = runtime::reverb_preset_settings(reverb_preset::room);
    const runtime::reverb_settings cave = runtime::reverb_preset_settings(reverb_preset::cave);
    CHECK(cave.room_size > room.room_size);
    CHECK(cave.mix > room.mix);

    audio_reverb_zone_component::config settings;
    settings.preset = reverb_preset::custom;
    settings.custom = {0.1f, 0.2f, 0.3f};
    const runtime::reverb_settings own = audio_reverb_zone_component{settings}.settings();
    CHECK(own.room_size == 0.1f);
    CHECK(own.damping == 0.2f);
    CHECK(own.mix == 0.3f);
}

TEST_CASE("audio reverb zone: a zone counts fully inside its volume and fades out across its blend distance")
{
    const math::mat4 identity{1.0f};
    const audio_reverb_zone_component box = box_zone({4.0f, 2.0f, 3.0f}, 2.0f, reverb_preset::hall);
    CHECK(box.weight(identity, {0.0f, 0.0f, 0.0f}) == 1.0f);
    CHECK(box.weight(identity, {4.0f, 2.0f, 0.0f}) == 1.0f);
    CHECK(box.weight(identity, {5.0f, 0.0f, 0.0f}) == doctest::Approx(0.5f));
    CHECK(box.weight(identity, {0.0f, 0.0f, 4.5f}) == doctest::Approx(0.25f));
    CHECK(box.weight(identity, {7.0f, 0.0f, 0.0f}) == 0.0f);

    audio_reverb_zone_component::config sharp;
    sharp.half_extents = {1.0f, 1.0f, 1.0f};
    sharp.blend_distance = 0.0f;
    CHECK(audio_reverb_zone_component{sharp}.weight(identity, {0.5f, 0.0f, 0.0f}) == 1.0f);
    CHECK(audio_reverb_zone_component{sharp}.weight(identity, {1.01f, 0.0f, 0.0f}) == 0.0f);

    audio_reverb_zone_component::config round;
    round.shape = reverb_zone_shape::sphere;
    round.radius = 3.0f;
    round.blend_distance = 1.0f;
    const audio_reverb_zone_component sphere{round};
    CHECK(sphere.weight(identity, {0.0f, 2.9f, 0.0f}) == 1.0f);
    CHECK(sphere.weight(identity, {0.0f, 0.0f, 3.5f}) == doctest::Approx(0.5f));
    CHECK(sphere.weight(identity, {5.0f, 0.0f, 0.0f}) == 0.0f);
}

TEST_CASE("audio reverb zone: a moved, turned or scaled node carries its zone with it, measured in the world")
{
    const audio_reverb_zone_component box = box_zone({1.0f, 1.0f, 1.0f}, 2.0f, reverb_preset::room);
    // Twice the size and moved to x = 10: the volume runs from x = 8 to 12, and fades out over two metres.
    const math::mat4 world =
        math::translate(math::mat4{1.0f}, {10.0f, 0.0f, 0.0f}) * math::scale(math::mat4{1.0f}, {2.0f, 2.0f, 2.0f});
    CHECK(box.weight(world, {11.5f, 0.0f, 0.0f}) == 1.0f);
    CHECK(box.weight(world, {13.0f, 0.0f, 0.0f}) == doctest::Approx(0.5f));
    CHECK(box.weight(world, {0.0f, 0.0f, 0.0f}) == 0.0f);
}

TEST_CASE("audio reverb zone: the blend fades to dry outside every zone and averages overlapping zones")
{
    const runtime::reverb_settings hall = runtime::reverb_preset_settings(reverb_preset::hall);
    const runtime::reverb_settings cave = runtime::reverb_preset_settings(reverb_preset::cave);
    CHECK(runtime::blend_reverb({}).mix == 0.0f);

    const runtime::weighted_reverb inside[] = {{hall, 1.0f}};
    CHECK(runtime::blend_reverb(inside).room_size == hall.room_size);
    CHECK(runtime::blend_reverb(inside).mix == hall.mix);

    const runtime::weighted_reverb edge[] = {{hall, 0.5f}};
    CHECK(runtime::blend_reverb(edge).room_size == doctest::Approx(hall.room_size));
    CHECK(runtime::blend_reverb(edge).mix == doctest::Approx(hall.mix * 0.5f));

    const runtime::weighted_reverb both[] = {{hall, 1.0f}, {cave, 1.0f}};
    CHECK(runtime::blend_reverb(both).room_size == doctest::Approx((hall.room_size + cave.room_size) * 0.5f));
    CHECK(runtime::blend_reverb(both).mix == doctest::Approx((hall.mix + cave.mix) * 0.5f));
}

TEST_CASE("audio reverb zone: walking from a hall into a cave changes the reverb smoothly")
{
    // A hall from x = -10 to 0 and a cave from x = 1 to 11, each fading out over two metres, so they overlap
    // between them; the reverb is sampled every centimetre from the hall's middle to the cave's.
    const audio_reverb_zone_component hall = box_zone({5.0f, 5.0f, 5.0f}, 2.0f, reverb_preset::hall);
    const audio_reverb_zone_component cave = box_zone({5.0f, 5.0f, 5.0f}, 2.0f, reverb_preset::cave);
    const math::mat4 hall_world = math::translate(math::mat4{1.0f}, {-5.0f, 0.0f, 0.0f});
    const math::mat4 cave_world = math::translate(math::mat4{1.0f}, {6.0f, 0.0f, 0.0f});

    runtime::reverb_settings previous{};
    float largest_step = 0.0f;
    for (int step = 0; step <= 1100; ++step)
    {
        const math::vec3 listener{-5.0f + static_cast<float>(step) * 0.01f, 0.0f, 0.0f};
        const runtime::weighted_reverb zones[] = {{hall.settings(), hall.weight(hall_world, listener)},
                                                  {cave.settings(), cave.weight(cave_world, listener)}};
        const runtime::reverb_settings now = runtime::blend_reverb(zones);
        if (step > 0)
        {
            largest_step = std::max({largest_step,
                                     std::abs(now.room_size - previous.room_size),
                                     std::abs(now.damping - previous.damping),
                                     std::abs(now.mix - previous.mix)});
        }
        previous = now;
    }
    // Starting in the hall and ending in the cave, no centimetre moves a setting by more than a sliver.
    CHECK(largest_step < 0.01f);
    CHECK(previous.room_size == doctest::Approx(runtime::reverb_preset_settings(reverb_preset::cave).room_size));
}

TEST_CASE("audio reverb zone: the zones drive their bus's reverb from where the listener stands")
{
    zone_fixture fixture;
    core::audio& mixer = *fixture.engine.audio;
    runtime::node& listener = fixture.scene().create_node(core::string_id{"ears"});
    listener.add_component(runtime::audio_listener_component{});
    runtime::node& cave = fixture.scene().create_node(core::string_id{"cave"});
    cave.transform.set_position({20.0f, 0.0f, 0.0f});
    cave.add_component(box_zone({5.0f, 5.0f, 5.0f}, 2.0f, reverb_preset::cave));
    fixture.frame();

    runtime::reverb_zone_mixer zones;
    // Far from the cave the effects bus gets a reverb, dry.
    zones.update(*fixture.engine.scenes, mixer);
    const std::uint32_t effect = zones.effect_of(core::audio_buses::effects);
    REQUIRE(effect != 0);
    REQUIRE(mixer.effect_params(effect) != nullptr);
    CHECK(mixer.effect_params(effect)->type == core::audio_effect_type::reverb);
    CHECK(mixer.effect_params(effect)->mix == 0.0f);

    // Inside it, the cave's reverb.
    listener.transform.set_position({20.0f, 1.0f, 0.0f});
    fixture.frame();
    zones.update(*fixture.engine.scenes, mixer);
    const runtime::reverb_settings expected = runtime::reverb_preset_settings(reverb_preset::cave);
    CHECK(mixer.effect_params(effect)->room_size == doctest::Approx(expected.room_size));
    CHECK(mixer.effect_params(effect)->mix == doctest::Approx(expected.mix));

    // With no zone left, the reverb comes off the bus.
    fixture.scene().destroy_node(cave);
    fixture.frame();
    zones.update(*fixture.engine.scenes, mixer);
    CHECK(zones.effect_of(core::audio_buses::effects) == 0);
    CHECK(mixer.effect_params(effect) == nullptr);
}

TEST_CASE("audio reverb zone: recorded rooms drive their bus's convolution, cross-faded without a jump")
{
    zone_fixture fixture;
    core::audio& mixer = *fixture.engine.audio;
    runtime::node& listener = fixture.scene().create_node(core::string_id{"ears"});
    listener.add_component(runtime::audio_listener_component{});

    // Two rooms of different responses side by side, 20 m apart, each fading over 4 m.
    std::vector<float> hall_samples(600 * 2, 0.0f);
    std::vector<float> tunnel_samples(300 * 2, 0.0f);
    for (std::size_t frame = 0; frame < 600; ++frame)
    {
        hall_samples[frame * 2] = std::exp(-0.01f * static_cast<float>(frame)) * ((frame % 7) < 3 ? 1.0f : -1.0f);
    }
    for (std::size_t frame = 0; frame < 300; ++frame)
    {
        tunnel_samples[frame * 2] = std::exp(-0.02f * static_cast<float>(frame)) * ((frame % 5) < 2 ? 1.0f : -1.0f);
    }
    const auto hall = std::make_shared<core::audio_impulse_response>(hall_samples.data(), 600, 48000, 1);
    const auto tunnel = std::make_shared<core::audio_impulse_response>(tunnel_samples.data(), 300, 48000, 1);
    const auto recorded = [](std::shared_ptr<const core::audio_impulse_response> response)
    {
        audio_reverb_zone_component::config settings;
        settings.half_extents = {8.0f, 8.0f, 8.0f};
        settings.blend_distance = 4.0f;
        settings.impulse_response = std::move(response);
        settings.wet_gain = 0.8f;
        settings.pre_delay = 0.02f;
        return audio_reverb_zone_component{settings};
    };
    runtime::node& west = fixture.scene().create_node(core::string_id{"west"});
    west.transform.set_position({-10.0f, 0.0f, 0.0f});
    west.add_component(recorded(hall));
    runtime::node& east = fixture.scene().create_node(core::string_id{"east"});
    east.transform.set_position({10.0f, 0.0f, 0.0f});
    east.add_component(recorded(tunnel));

    runtime::reverb_zone_mixer zones;
    listener.transform.set_position({-10.0f, 0.0f, 0.0f});
    fixture.frame();
    zones.update(*fixture.engine.scenes, mixer);
    const std::uint32_t effect = zones.convolution_of(core::audio_buses::effects);
    REQUIRE(effect != 0);
    CHECK(zones.effect_of(core::audio_buses::effects) == 0);
    const core::audio_effect_params* params = mixer.effect_params(effect);
    REQUIRE(params != nullptr);
    CHECK(params->type == core::audio_effect_type::convolution);
    CHECK(params->response == hall);
    CHECK(params->wet_gain == doctest::Approx(0.8f));
    CHECK(params->pre_delay == doctest::Approx(0.02f));

    // Walking east a step at a time: the hall fades as the tunnel comes in, each wet gain moving a little a step,
    // and the hall keeps its slot throughout.
    float hall_wet = params->wet_gain;
    float tunnel_wet = params->second_wet_gain;
    for (int step = 1; step <= 100; ++step)
    {
        listener.transform.set_position({-10.0f + 0.2f * static_cast<float>(step), 0.0f, 0.0f});
        fixture.frame();
        zones.update(*fixture.engine.scenes, mixer);
        params = mixer.effect_params(effect);
        REQUIRE(params != nullptr);
        CHECK(params->response == hall);
        CHECK(std::abs(params->wet_gain - hall_wet) <= 0.05f);
        CHECK(std::abs(params->second_wet_gain - tunnel_wet) <= 0.05f);
        hall_wet = params->wet_gain;
        tunnel_wet = params->second_wet_gain;
    }
    CHECK(params->second_response == tunnel);
    CHECK(hall_wet == 0.0f);
    CHECK(tunnel_wet == doctest::Approx(0.8f));

    // With no recorded room left, the convolution comes off the bus.
    fixture.scene().destroy_node(west);
    fixture.scene().destroy_node(east);
    fixture.frame();
    zones.update(*fixture.engine.scenes, mixer);
    CHECK(zones.convolution_of(core::audio_buses::effects) == 0);
    CHECK(mixer.effect_params(effect) == nullptr);
}

TEST_CASE("audio reverb zone: a third recorded room waits for a slot that has fallen silent")
{
    zone_fixture fixture;
    core::audio& mixer = *fixture.engine.audio;
    runtime::node& listener = fixture.scene().create_node(core::string_id{"ears"});
    listener.add_component(runtime::audio_listener_component{});
    std::vector<std::shared_ptr<const core::audio_impulse_response>> responses;
    for (int index = 0; index < 3; ++index)
    {
        std::vector<float> samples(200 * 2, 0.0f);
        samples[static_cast<std::size_t>(index) * 2] = 1.0f;
        responses.push_back(std::make_shared<core::audio_impulse_response>(samples.data(), 200, 48000, 1));
        audio_reverb_zone_component::config settings;
        settings.shape = reverb_zone_shape::sphere;
        settings.radius = 1.0f;
        settings.blend_distance = 0.0f;
        settings.impulse_response = responses.back();
        runtime::node& room = fixture.scene().create_node(core::string_id{"room" + std::to_string(index)});
        room.transform.set_position({100.0f * static_cast<float>(index), 0.0f, 0.0f});
        room.add_component(audio_reverb_zone_component{settings});
    }
    runtime::reverb_zone_mixer zones;
    const auto go = [&](float x)
    {
        listener.transform.set_position({x, 0.0f, 0.0f});
        fixture.frame();
        zones.update(*fixture.engine.scenes, mixer);
        return mixer.effect_params(zones.convolution_of(core::audio_buses::effects));
    };
    const core::audio_effect_params* params = go(0.0f);
    REQUIRE(params != nullptr);
    CHECK(params->response == responses[0]);
    params = go(100.0f);
    CHECK(params->response == responses[0]);
    CHECK(params->wet_gain == 0.0f);
    CHECK(params->second_response == responses[1]);
    // The third room takes the slot of the first, silent since the frame before, while the second fades out.
    params = go(200.0f);
    CHECK(params->second_response == responses[1]);
    CHECK(params->second_wet_gain == 0.0f);
    CHECK(params->response == responses[2]);
    CHECK(params->wet_gain > 0.0f);
}
