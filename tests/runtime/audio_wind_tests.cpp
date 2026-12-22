// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/wind.hpp>

// A source playing a constant level while the wind changes, its mix pulled as
// the device's thread would.

namespace
{
    constexpr std::size_t k_channels = core::audio::k_mixer_channels;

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

    struct windy_scene
    {
        explicit windy_scene(float wind_gain, const char* wind_parameter = "")
        {
            auto output = std::make_unique<pulled_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
            services.audio = mixer.get();
            services.wind = &wind;
            scenes.init();

            auto clip = std::make_shared<core::audio_clip>();
            clip->frame_count = 4096;
            clip->source_channels = 1;
            clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * k_channels, 0.5f);
            runtime::audio_source_component::config settings;
            settings.clip = std::move(clip);
            settings.loop = true;
            settings.play_on_attach = true;
            settings.gain = 0.5f;
            settings.wind_gain = wind_gain;
            settings.wind_parameter = wind_parameter;
            node = &scenes.persistent_scene().create_node(core::string_id{"leaves"});
            node->add_component(runtime::audio_source_component{settings});
        }

        ~windy_scene()
        {
            scenes.quit();
            mixer->quit();
        }

        windy_scene(const windy_scene&) = delete;
        windy_scene& operator=(const windy_scene&) = delete;

        runtime::audio_source_component& source()
        {
            return *node->get_component<runtime::audio_source_component>();
        }

        // A steady wind of @p speed metres per second at every height.
        void blow(float speed)
        {
            rendering_engine::wind_settings settings;
            settings.speed = speed;
            settings.gust_strength = 0.0f;
            settings.height_exponent = 0.0f;
            wind.set(settings);
        }

        // The left channel's level once the gain has settled.
        float level()
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            runtime::sync_audio_poses(scenes, *mixer);
            mixer->update(0.0);
            std::vector<float> block(core::audio::k_block_frames * k_channels);
            for (int i = 0; i < 8; ++i)
            {
                (*render)(block.data(), core::audio::k_block_frames);
            }
            return block[block.size() - k_channels];
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        runtime::wind_system wind;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* node{nullptr};
    };
} // namespace

TEST_CASE("audio wind: a source's gain comes and goes with the wind by its share")
{
    windy_scene all{1.0f};
    windy_scene half{0.5f};
    windy_scene none{0.0f};
    const float full = none.level();
    REQUIRE(full > 0.0f);

    // Without a wind the share that follows it is silent.
    CHECK(all.level() == doctest::Approx(0.0f));
    CHECK(half.level() == doctest::Approx(0.5f * full));

    // Half as fast as the fastest the level tells apart.
    for (windy_scene* scene : {&all, &half, &none})
    {
        scene->blow(0.5f * rendering_engine::wind_full_speed);
    }
    CHECK(all.level() == doctest::Approx(0.5f * full));
    CHECK(half.level() == doctest::Approx(0.75f * full));
    CHECK(none.level() == full);
    CHECK(all.source().wind_level() == doctest::Approx(0.5f));

    // The source's own gain is still what it was set to, and still scales it.
    CHECK(all.source().gain() == 0.5f);
    all.source().set_gain(0.25f);
    CHECK(all.level() == doctest::Approx(0.25f * full));

    // It leaves the wind alone again.
    all.source().set_wind_gain(0.0f);
    CHECK(all.level() == doctest::Approx(0.5f * full));
}

TEST_CASE("audio wind: the wind's level drives the parameter a source names")
{
    windy_scene scene{0.0f, "gale"};
    scene.source().set_parameter("rain", 0.3f);
    scene.level();
    CHECK(scene.source().parameter("gale") == 0.0f);
    scene.blow(0.25f * rendering_engine::wind_full_speed);
    scene.level();
    CHECK(scene.source().parameter("gale") == doctest::Approx(0.25f));
    CHECK(scene.source().parameter("rain") == 0.3f);

    // Another name takes the level from the next frame, though the wind held.
    scene.source().set_wind_parameter("howl");
    scene.level();
    CHECK(scene.source().parameter("howl") == doctest::Approx(0.25f));
    scene.wind.clear();
    scene.level();
    CHECK(scene.source().parameter("howl") == 0.0f);
    CHECK(scene.source().parameter("gale") == doctest::Approx(0.25f));
}
