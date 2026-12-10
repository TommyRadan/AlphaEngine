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
#include <core/math/dmat4.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_propagation.hpp>
#include <runtime/components/audio_room_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// Rooms of 10 m by 10 m by 4 m: A around the origin, B east of it, C north of
// B, joined by doorways on their shared walls.
namespace
{
    namespace math = core::math;

    runtime::propagation_room room_at_point(double x, double y)
    {
        return {math::translate(math::dvec3{x, y, 0.0}), math::vec3{5.0f, 5.0f, 2.0f}};
    }

    // A doorway @p width wide at @p center facing @p normal, across @p across, @p open.
    runtime::propagation_portal doorway(
        const math::dvec3& center, const math::vec3& normal, const math::vec3& across, float width, float open = 1.0f)
    {
        runtime::propagation_portal portal;
        portal.center = center;
        portal.normal = normal;
        portal.across = across;
        portal.up = math::vec3{0.0f, 0.0f, 1.0f};
        portal.half_width = width * 0.5f;
        portal.half_height = 1.0f;
        portal.open = open;
        return portal;
    }

    double gap(const math::dvec3& a, const math::dvec3& b)
    {
        const math::dvec3 d = a - b;
        return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    }
} // namespace

TEST_CASE("sound propagation: a point is in the smallest room holding it, and a portal joins the rooms either side")
{
    std::vector<runtime::propagation_room> rooms{room_at_point(0.0, 0.0), room_at_point(10.0, 0.0)};
    // A closet inside A.
    rooms.push_back({math::translate(math::dvec3{-3.0, 0.0, 0.0}), math::vec3{1.0f, 1.0f, 2.0f}});
    CHECK(runtime::room_at(rooms, {0.0, 0.0, 0.0}) == 0);
    CHECK(runtime::room_at(rooms, {12.0, 1.0, 0.0}) == 1);
    CHECK(runtime::room_at(rooms, {-3.0, 0.5, 0.0}) == 2);
    CHECK(runtime::room_at(rooms, {30.0, 0.0, 0.0}) == -1);

    std::vector<runtime::propagation_portal> portals{
        doorway({5.0, 0.0, 0.0}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 1.0f)};
    runtime::join_portals(rooms, portals);
    CHECK(portals[0].front == 1);
    CHECK(portals[0].back == 0);
}

TEST_CASE("sound propagation: the path through a chain of rooms passes each doorway and bends at them")
{
    const std::vector<runtime::propagation_room> rooms{
        room_at_point(0.0, 0.0), room_at_point(10.0, 0.0), room_at_point(10.0, 10.0)};
    std::vector<runtime::propagation_portal> portals{
        doorway({5.0, 0.0, 0.0}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 1.0f),
        doorway({10.0, 5.0, 0.0}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 1.0f),
        // A doorway from A straight into nowhere, which no path takes.
        doorway({-5.0, 0.0, 0.0}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 1.0f)};
    runtime::join_portals(rooms, portals);
    const math::dvec3 source{0.0, 0.0, 0.0};
    const math::dvec3 listener{10.0, 10.0, 0.0};
    const runtime::propagation_path path = runtime::find_propagation_path(rooms, portals, source, 0, listener, 2);
    REQUIRE(path.found);
    REQUIRE(path.points.size() == 2);
    // Through A's east doorway, then B's north one, which the sound seems to come from.
    CHECK(path.points[0].x == doctest::Approx(5.0));
    CHECK(std::abs(path.points[0].y) <= 0.5 + 1e-9);
    CHECK(path.apparent.y == doctest::Approx(5.0));
    CHECK(std::abs(path.apparent.x - 10.0) <= 0.5 + 1e-9);
    const double length =
        gap(source, path.points[0]) + gap(path.points[0], path.points[1]) + gap(path.points[1], listener);
    CHECK(path.length == doctest::Approx(length));
    CHECK(path.length >= gap(source, listener));
    CHECK(path.gain == 1.0f);
    // A path that turns is muffled; the voice plays towards the doorway at the path's length.
    CHECK(path.cutoff < 20000.0f);
    CHECK(gap(path.placed, listener) == doctest::Approx(path.length));
    const math::dvec3 towards = path.apparent - listener;
    const math::dvec3 placed = path.placed - listener;
    CHECK(towards.x * placed.y - towards.y * placed.x == doctest::Approx(0.0).epsilon(1e-6));

    // The same rooms, the listener in the source's room: no path; one portal too few: none either.
    CHECK_FALSE(runtime::find_propagation_path(rooms, portals, source, 0, {1.0, 1.0, 0.0}, 0).found);
    CHECK_FALSE(runtime::find_propagation_path(rooms, portals, source, 0, listener, 2, 1).found);
}

TEST_CASE("sound propagation: the sound seems to come from the doorway's nearest point to the straight way")
{
    const std::vector<runtime::propagation_room> rooms{room_at_point(0.0, 0.0), room_at_point(10.0, 0.0)};
    std::vector<runtime::propagation_portal> portals{
        doorway({5.0, 0.0, 0.0}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 2.0f)};
    runtime::join_portals(rooms, portals);
    // The straight way at y = 4 passes the wall beside the doorway, which spans y from -1 to 1.
    const math::dvec3 source{0.0, 4.0, 0.0};
    const math::dvec3 listener{10.0, 4.0, 0.0};
    const runtime::propagation_path path = runtime::find_propagation_path(rooms, portals, source, 0, listener, 1);
    REQUIRE(path.found);
    CHECK(path.apparent.x == doctest::Approx(5.0));
    CHECK(path.apparent.y == doctest::Approx(1.0));
    CHECK(path.length == doctest::Approx(2.0 * std::sqrt(25.0 + 9.0)));
    // Through a doorway in line with both, it goes straight: no bend, no muffling.
    const runtime::propagation_path straight =
        runtime::find_propagation_path(rooms, portals, {0.0, 0.0, 0.0}, 0, {10.0, 0.0, 0.0}, 1);
    REQUIRE(straight.found);
    CHECK(straight.length == doctest::Approx(10.0));
    CHECK(straight.cutoff == doctest::Approx(20000.0f));
}

TEST_CASE("sound propagation: a closed doorway cuts the path, and a part-open one scales it")
{
    const std::vector<runtime::propagation_room> rooms{room_at_point(0.0, 0.0), room_at_point(10.0, 0.0)};
    std::vector<runtime::propagation_portal> portals{
        doorway({5.0, 0.0, 0.0}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 1.0f, 0.0f)};
    runtime::join_portals(rooms, portals);
    CHECK_FALSE(runtime::find_propagation_path(rooms, portals, {0.0, 0.0, 0.0}, 0, {10.0, 0.0, 0.0}, 1).found);
    portals[0].open = 0.25f;
    const runtime::propagation_path path =
        runtime::find_propagation_path(rooms, portals, {0.0, 0.0, 0.0}, 0, {10.0, 0.0, 0.0}, 1);
    REQUIRE(path.found);
    CHECK(path.gain == doctest::Approx(0.25f));
}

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

    // Two rooms joined by a doorway, a listener in one and a looping source of a constant level in the other.
    struct house
    {
        house()
        {
            auto output = std::make_unique<pulled_output>();
            render = output->m_render;
            mixer = std::make_unique<core::audio>(std::move(output), nullptr);
            mixer->init();
            services.audio = mixer.get();
            scenes.init();
            runtime::scene& scene = scenes.persistent_scene();
            for (const double x : {0.0, 10.0})
            {
                runtime::node& room = scene.create_node(core::string_id{x == 0.0 ? "west" : "east"});
                room.transform.set_position(math::dvec3{x, 0.0, 0.0});
                room.add_component(runtime::audio_room_component{});
            }
            door = &scene.create_node(core::string_id{"door"});
            door->transform.set_position(math::dvec3{5.0, 3.0, 0.0});
            door->add_component(runtime::audio_portal_component{});
            runtime::node& ears = scene.create_node(core::string_id{"ears"});
            ears.transform.set_position(math::dvec3{10.0, 0.0, 0.0});
            ears.add_component(runtime::audio_listener_component{});
            auto clip = std::make_shared<core::audio_clip>();
            clip->frame_count = 4096;
            clip->samples.assign(static_cast<std::size_t>(clip->frame_count) * 2, 0.5f);
            runtime::audio_source_component::config settings;
            settings.clip = clip;
            settings.loop = true;
            settings.spatial = true;
            settings.play_on_attach = true;
            settings.min_distance = 1.0f;
            settings.max_distance = 40.0f;
            radio = &scene.create_node(core::string_id{"radio"});
            radio->transform.set_position(math::dvec3{0.0, 0.0, 0.0});
            radio->add_component(runtime::audio_source_component{settings});
        }

        ~house()
        {
            scenes.quit();
            mixer->quit();
        }

        house(const house&) = delete;
        house& operator=(const house&) = delete;

        runtime::audio_source_component& source()
        {
            return *radio->get_component<runtime::audio_source_component>();
        }

        // A second of frames: poses, propagation and mix; the level of the last block, both channels summed.
        float settle()
        {
            float level = 0.0f;
            std::vector<float> block(core::audio::k_block_frames * 2);
            for (int frame = 0; frame < 60; ++frame)
            {
                scenes.apply_deferred();
                scenes.propagate_transforms();
                runtime::sync_audio_poses(scenes, *mixer);
                runtime::update_sound_propagation(scenes, *mixer, false, 1.0f / 60.0f);
                mixer->update(0.0);
                (*render)(block.data(), core::audio::k_block_frames);
                level = std::abs(block[block.size() - 2]) + std::abs(block[block.size() - 1]);
            }
            return level;
        }

        std::shared_ptr<core::audio_output::render_function> render;
        std::unique_ptr<core::audio> mixer;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* door{nullptr};
        runtime::node* radio{nullptr};
    };
} // namespace

TEST_CASE("sound propagation: a source in the next room plays from the doorway, and quieter once the door shuts")
{
    house home;
    const float open = home.settle();
    runtime::audio_source_component& radio = home.source();
    CHECK(radio.is_propagated());
    CHECK(radio.propagation_weight() > 0.9f);
    // It seems to come from the doorway, not straight through the wall.
    CHECK(radio.apparent_position().x == doctest::Approx(5.0));
    CHECK(std::abs(radio.apparent_position().y - 3.0) <= 0.5 + 1e-9);

    home.door->get_component<runtime::audio_portal_component>()->set_open(0.0f);
    const float shut = home.settle();
    CHECK(radio.propagation_weight() < 0.05f);
    CHECK(shut < open * 0.5f);
    CHECK(shut > 0.0f);

    // Brought into the listener's room it plays as it is.
    home.radio->transform.set_position(math::dvec3{12.0, 0.0, 0.0});
    home.settle();
    CHECK_FALSE(radio.is_propagated());
    CHECK(radio.apparent_position().x == doctest::Approx(12.0));
}
