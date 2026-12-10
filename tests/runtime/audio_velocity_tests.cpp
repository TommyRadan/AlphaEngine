// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/audio_velocity.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// The velocities the audio_poses system measures for the Doppler shift, and a source passing the listener.
namespace
{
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

    // A scene whose services hold a mixer over a pulled device.
    struct audio_scene
    {
        audio_scene()
        {
            auto output = std::make_unique<pulled_output>();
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

        // The poses settled and handed over, @p seconds after the previous frame.
        void frame(double seconds)
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            runtime::sync_audio_poses(scenes, *mixer, seconds);
            mixer->update(0.0);
        }

        rendering_engine::render_world world;
        runtime::engine_services services;
        std::unique_ptr<core::audio> mixer;
        runtime::scene_manager scenes{world, &services};
    };

    std::shared_ptr<core::audio_clip> looping_clip()
    {
        auto clip = std::make_shared<core::audio_clip>();
        clip->frame_count = 4096;
        clip->source_channels = 1;
        clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * core::audio::k_mixer_channels, 0.5f);
        return clip;
    }
} // namespace

TEST_CASE("audio velocity: the distance moved over the time, at rest after a reset, an explicit one while set")
{
    runtime::audio_velocity motion;
    CHECK(motion.measure({1.0, 2.0, 3.0}, 0.5) == core::math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(motion.measure({2.0, 2.0, 3.0}, 0.5) == core::math::vec3{2.0f, 0.0f, 0.0f});
    // No time passed: the velocity holds.
    CHECK(motion.measure({2.0, 2.0, 3.0}, 0.0) == core::math::vec3{2.0f, 0.0f, 0.0f});
    // A teleport after a reset reads as at rest.
    motion.reset();
    CHECK(motion.resets() == 1);
    CHECK(motion.measure({1000.0, 0.0, 0.0}, 0.5) == core::math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(motion.measure({1000.0, 1.0, 0.0}, 0.25) == core::math::vec3{0.0f, 4.0f, 0.0f});
    // An explicit velocity holds whatever the node does, until measuring again, from rest.
    motion.set({0.0f, 0.0f, 9.0f});
    CHECK(motion.is_explicit());
    CHECK(motion.measure({0.0, 0.0, 0.0}, 0.5) == core::math::vec3{0.0f, 0.0f, 9.0f});
    motion.measure_again();
    CHECK_FALSE(motion.is_explicit());
    CHECK(motion.measure({1.0, 0.0, 0.0}, 0.5) == core::math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(motion.measure({2.0, 0.0, 0.0}, 0.5) == core::math::vec3{2.0f, 0.0f, 0.0f});
}

TEST_CASE("audio velocity: a source passing the listener raises its Doppler rate, then lowers it")
{
    audio_scene audio;
    runtime::node& ears = audio.scenes.persistent_scene().create_node(core::string_id{"ears"});
    ears.add_component(runtime::audio_listener_component{});
    runtime::node& drone = audio.scenes.persistent_scene().create_node(core::string_id{"drone"});
    drone.transform.set_position({-100.0, 5.0, 0.0});
    runtime::audio_source_component::config config;
    config.clip = looping_clip();
    config.loop = true;
    config.spatial = true;
    config.max_distance = 500.0f;
    config.play_on_attach = true;
    runtime::audio_source_component& source = *drone.add_component(runtime::audio_source_component{config});
    audio.frame(0.1);
    CHECK(source.doppler_rate() == 1.0f);

    // 34.3 m/s along +X, a tenth of the speed of sound: on its way in, nearly the full rise.
    const double step = 0.1;
    float highest = 0.0f;
    float lowest = 10.0f;
    float before = 0.0f;
    float after = 0.0f;
    for (int frame = 1; frame <= 60; ++frame)
    {
        drone.transform.set_position({-100.0 + 3.43 * frame, 5.0, 0.0});
        audio.frame(step);
        const float rate = source.doppler_rate();
        highest = std::max(highest, rate);
        lowest = std::min(lowest, rate);
        if (frame == 2)
        {
            before = rate;
        }
        after = rate;
    }
    CHECK(source.motion().velocity().x == doctest::Approx(34.3f));
    CHECK(before > 1.1f);
    CHECK(highest == doctest::Approx(1.0f / 0.9f).epsilon(0.01));
    CHECK(after < 1.0f);
    CHECK(lowest == doctest::Approx(1.0f / 1.1f).epsilon(0.02));

    // A teleport after a reset shifts nothing; an explicit velocity shifts as if it moved.
    source.motion().reset();
    drone.transform.set_position({50.0, 0.0, 0.0});
    audio.frame(step);
    CHECK(source.doppler_rate() == 1.0f);
    source.motion().set({-34.3f, 0.0f, 0.0f});
    audio.frame(step);
    CHECK(source.doppler_rate() == doctest::Approx(1.0f / 0.9f));

    // The listener's own velocity counts too.
    source.motion().set({0.0f, 0.0f, 0.0f});
    ears.get_component<runtime::audio_listener_component>()->motion().set({34.3f, 0.0f, 0.0f});
    audio.frame(step);
    CHECK(source.doppler_rate() == doctest::Approx(1.1f));
}
