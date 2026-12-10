// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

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
