// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/audio_encode.hpp>
#include <assets/sound_container.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/sound_player.hpp>
#include <tests/support/test_support.hpp>

// A listener and a source placed at the world's origin and 100 km from it,
// whose mix is compared block by block: the engine hands the mix positions
// relative to the active listener (runtime::sync_audio_poses), so both hear
// the same gain and pan.

namespace
{
    namespace math = core::math;

    constexpr std::size_t k_channels = core::audio::k_mixer_channels;

    // A playback device the test pulls the mix from, as the device's thread would.
    struct pulled_output : core::audio_output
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
            return "pulled";
        }

        std::shared_ptr<render_function> m_render = std::make_shared<render_function>();
    };

    // A looping mono clip of a constant level.
    std::shared_ptr<core::audio_clip> constant_clip()
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = 4096;
        clip->source_channels = 1;
        clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * k_channels, 0.5f);
        return clip;
    }

    // A scene whose services hold a mixer over a pulled device.
    struct audio_scene
    {
        audio_scene()
        {
            auto output = std::make_unique<pulled_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
            services.audio = mixer.get();
            scenes.init();
        }

        ~audio_scene()
        {
            scenes.quit();
            mixer->quit();
        }

        audio_scene(const audio_scene&) = delete;
        audio_scene& operator=(const audio_scene&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        // The poses handed over, and the last of a few blocks of the mix: its left and right levels.
        std::pair<float, float> frame()
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            runtime::sync_audio_poses(scenes, *mixer);
            mixer->update(0.0);
            std::vector<float> block(core::audio::k_block_frames * k_channels);
            for (int i = 0; i < 4; ++i)
            {
                (*render)(block.data(), core::audio::k_block_frames);
            }
            return {block[block.size() - 2], block[block.size() - 1]};
        }

        // The poses handed over and the containers' voices placed, and the root
        // mean square of each channel over the next few blocks.
        std::pair<float, float> loudness()
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            runtime::sync_audio_poses(scenes, *mixer);
            services.sounds->update(0.0);
            mixer->update(0.0);
            std::vector<float> block(core::audio::k_block_frames * k_channels);
            double left = 0.0;
            double right = 0.0;
            for (int i = 0; i < 4; ++i)
            {
                (*render)(block.data(), core::audio::k_block_frames);
                for (std::size_t frame = 0; frame < core::audio::k_block_frames; ++frame)
                {
                    left += static_cast<double>(block[frame * 2]) * block[frame * 2];
                    right += static_cast<double>(block[frame * 2 + 1]) * block[frame * 2 + 1];
                }
            }
            return {static_cast<float>(std::sqrt(left)), static_cast<float>(std::sqrt(right))};
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };

    // A listener at @p at and a source just off it, ahead and to one side: the levels the mix plays it at.
    std::pair<float, float> levels_at(const math::dvec3& at)
    {
        audio_scene audio;
        runtime::node& ears = audio.scene().create_node(core::string_id{"ears"});
        ears.transform.set_position(at);
        ears.add_component(runtime::audio_listener_component{});
        runtime::audio_source_component::config settings;
        settings.clip = constant_clip();
        settings.loop = true;
        settings.spatial = true;
        settings.play_on_attach = true;
        settings.min_distance = 0.1f;
        settings.max_distance = 10.0f;
        runtime::node& radio = audio.scene().create_node(core::string_id{"radio"});
        radio.transform.set_position(at + math::dvec3{0.31, 0.47, 0.0});
        radio.add_component(runtime::audio_source_component{settings});
        audio.frame();
        CHECK(audio.mixer->origin() == ears.world_position());
        return audio.frame();
    }
} // namespace

TEST_CASE("large world audio: a source 100 km from the origin plays at the gain and pan it plays at near it")
{
    const std::pair<float, float> near = levels_at(math::dvec3{});
    const std::pair<float, float> far = levels_at(math::dvec3{100000.37, -100000.81, 0.0});
    REQUIRE(near.first > 0.0f);
    REQUIRE(near.first != doctest::Approx(near.second));
    CHECK(far.first == doctest::Approx(near.first).epsilon(1e-5));
    CHECK(far.second == doctest::Approx(near.second).epsilon(1e-5));
}

TEST_CASE("large world audio: a sound container 100 km from the origin plays as it plays near it")
{
    // A looping tone, as a container's clip.
    const tests::temporary_directory directory;
    assets::pcm_audio tone;
    tone.channels = 1;
    tone.sample_rate = 48000;
    for (std::size_t i = 0; i < 48000; ++i)
    {
        tone.samples.push_back(0.5f * static_cast<float>(std::sin(static_cast<double>(i) * 0.0523598776)));
    }
    std::string error;
    const std::vector<std::byte> bytes = assets::encode_ogg_vorbis(tone, 0.3f, error);
    REQUIRE_MESSAGE(!bytes.empty(), error);
    REQUIRE(core::os::write_file(directory.path() / "tone.ogg", bytes.data(), bytes.size()));
    std::optional<assets::sound_container> parsed = assets::parse_sound_container(
        R"({ "format": "alphaengine.sound", "version": 1, "root":
            { "type": "random", "children": [ { "type": "clip", "clip": "tone.ogg", "loop": true } ] } })",
        "tone",
        error);
    REQUIRE_MESSAGE(parsed.has_value(), error);
    const auto sound = std::make_shared<const assets::sound_container>(std::move(*parsed));

    // A listener at @p at and the container just off it, ahead and to one side: the loudness of each channel.
    const auto loudness_at = [&](const math::dvec3& at)
    {
        audio_scene audio;
        runtime::sound_player player{*audio.mixer, [&directory](const std::string& reference) {
                                         return core::os::path_to_utf8(directory.path() / reference);
                                     }};
        audio.services.sounds = &player;
        runtime::node& ears = audio.scene().create_node(core::string_id{"ears"});
        ears.transform.set_position(at);
        ears.add_component(runtime::audio_listener_component{});
        runtime::audio_source_component::config settings;
        settings.sound = sound;
        settings.spatial = true;
        settings.play_on_attach = true;
        settings.min_distance = 0.1f;
        settings.max_distance = 10.0f;
        runtime::node& radio = audio.scene().create_node(core::string_id{"radio"});
        radio.transform.set_position(at + math::dvec3{0.31, 0.47, 0.0});
        radio.add_component(runtime::audio_source_component{settings});
        audio.loudness();
        CHECK(audio.mixer->origin() == ears.world_position());
        const std::pair<float, float> levels = audio.loudness();
        // The source lets go of its instance while the player is still there.
        radio.get_component<runtime::audio_source_component>()->stop();
        return levels;
    };

    const std::pair<float, float> near = loudness_at(math::dvec3{});
    const std::pair<float, float> far = loudness_at(math::dvec3{100000.37, -100000.81, 0.0});
    REQUIRE(near.first > 0.0f);
    REQUIRE(near.first != doctest::Approx(near.second));
    CHECK(far.first == doctest::Approx(near.first).epsilon(1e-4));
    CHECK(far.second == doctest::Approx(near.second).epsilon(1e-4));
}

TEST_CASE("large world audio: a reverb zone 100 km from the origin weighs the listener as one at it")
{
    runtime::audio_reverb_zone_component::config settings;
    settings.shape = runtime::reverb_zone_shape::box;
    settings.half_extents = math::vec3{5.0f, 5.0f, 5.0f};
    settings.blend_distance = 2.0f;
    const runtime::audio_reverb_zone_component zone{settings};
    const math::dvec3 offset{100000.37, -100000.81, 0.0};
    // A listener 1.003 m into the blend, partly in the zone.
    const math::dvec3 listener{6.003, 0.0, 0.0};
    const float near = zone.weight(math::relative_to(math::dmat4{1.0}, listener), math::vec3{});
    const float far = zone.weight(math::relative_to(math::translate(offset), offset + listener), math::vec3{});
    REQUIRE(near > 0.0f);
    REQUIRE(near < 1.0f);
    CHECK(far == doctest::Approx(near).epsilon(1e-5));
}

TEST_CASE("large world audio: a source's and the listener's velocities come from their movement, far from the origin")
{
    audio_scene audio;
    const math::dvec3 far{100000.0, 0.0, 0.0};
    runtime::node& ears = audio.scene().create_node(core::string_id{"ears"});
    ears.transform.set_position(far);
    ears.add_component(runtime::audio_listener_component{});
    runtime::audio_source_component::config settings;
    settings.clip = constant_clip();
    settings.loop = true;
    settings.spatial = true;
    settings.play_on_attach = true;
    settings.doppler = 1.0f;
    runtime::node& drone = audio.scene().create_node(core::string_id{"drone"});
    drone.transform.set_position(far + math::dvec3{0.0, 50.0, 0.0});
    drone.add_component(runtime::audio_source_component{settings});
    const auto step = [&audio](double seconds)
    {
        audio.scenes.apply_deferred();
        audio.scenes.propagate_transforms();
        runtime::sync_audio_poses(audio.scenes, *audio.mixer, seconds);
        audio.mixer->update(0.0);
    };
    step(0.1);
    runtime::audio_source_component* source = drone.get_component<runtime::audio_source_component>();
    REQUIRE(source != nullptr);
    CHECK(source->doppler_rate() == 1.0f);

    // A tenth of the speed of sound towards the listener: a tenth of a second, 3.43 m.
    drone.transform.set_position(far + math::dvec3{0.0, 50.0 - 3.43, 0.0});
    step(0.1);
    CHECK(source->velocity().y == doctest::Approx(-34.3f).epsilon(0.001));
    CHECK(source->doppler_rate() == doctest::Approx(343.0f / (343.0f - 34.3f)).epsilon(0.001));

    // A teleport reads as still, not as a burst of speed.
    source->reset_velocity();
    drone.transform.set_position(far + math::dvec3{0.0, 500.0, 0.0});
    step(0.1);
    CHECK(source->velocity().y == 0.0f);
    CHECK(source->doppler_rate() == 1.0f);

    // An explicit velocity holds until cleared; the listener's own movement counts too.
    source->set_velocity({0.0f, 34.3f, 0.0f});
    step(0.1);
    CHECK(source->doppler_rate() == doctest::Approx(343.0f / (343.0f + 34.3f)).epsilon(0.001));
    source->clear_velocity();
    step(0.1);
    ears.transform.set_position(far + math::dvec3{0.0, 3.43, 0.0});
    step(0.1);
    CHECK(ears.get_component<runtime::audio_listener_component>()->velocity().y ==
          doctest::Approx(34.3f).epsilon(0.001));
    CHECK(source->doppler_rate() == doctest::Approx((343.0f + 34.3f) / 343.0f).epsilon(0.001));
}
