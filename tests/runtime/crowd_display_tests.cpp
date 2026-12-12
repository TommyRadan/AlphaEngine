// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string_view>

#include <core/math/mat4.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/crowd_display_component.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/display_bands.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    using runtime::crowd::display_band;
    using runtime::crowd::display_bands;
    using runtime::crowd::select_display_band;
} // namespace

TEST_CASE("crowd display: an agent's band follows its distance, going out past a margin and coming back at once")
{
    const display_bands bands{
        .mid_distance = 20.0f, .impostor_distance = 60.0f, .max_distance = 200.0f, .margin = 2.0f};

    // From nothing nearer than near, each distance's band.
    CHECK(select_display_band(5.0, bands, display_band::near) == display_band::near);
    CHECK(select_display_band(30.0, bands, display_band::near) == display_band::mid);
    CHECK(select_display_band(100.0, bands, display_band::near) == display_band::impostor);
    CHECK(select_display_band(500.0, bands, display_band::near) == display_band::hidden);

    // Going out: within the margin past a band's distance it stays where it was.
    CHECK(select_display_band(21.0, bands, display_band::near) == display_band::near);
    CHECK(select_display_band(22.5, bands, display_band::near) == display_band::mid);
    CHECK(select_display_band(61.0, bands, display_band::mid) == display_band::mid);
    CHECK(select_display_band(62.5, bands, display_band::mid) == display_band::impostor);
    CHECK(select_display_band(201.0, bands, display_band::impostor) == display_band::impostor);
    CHECK(select_display_band(202.5, bands, display_band::impostor) == display_band::hidden);

    // Coming back: as soon as it is within a band's distance.
    CHECK(select_display_band(21.0, bands, display_band::mid) == display_band::mid);
    CHECK(select_display_band(19.5, bands, display_band::mid) == display_band::near);
    CHECK(select_display_band(59.5, bands, display_band::impostor) == display_band::mid);
    CHECK(select_display_band(10.0, bands, display_band::hidden) == display_band::near);
    CHECK(select_display_band(150.0, bands, display_band::hidden) == display_band::impostor);

    // An agent walking out and back again changes band once each way at each edge.
    display_band band = display_band::near;
    int changes = 0;
    for (int step = 0; step <= 400; ++step)
    {
        const double distance = step <= 200 ? step * 0.5 : (400 - step) * 0.5;
        const display_band next = select_display_band(distance, bands, band);
        changes += next != band ? 1 : 0;
        band = next;
    }
    CHECK(changes == 4);
    CHECK(band == display_band::near);
}

TEST_CASE("crowd display: a negative margin counts as none, so a band never flips between frames")
{
    const display_bands bands{
        .mid_distance = 20.0f, .impostor_distance = 60.0f, .max_distance = 200.0f, .margin = -3.0f};
    // Between an edge and that edge less the margin, frame after frame from either side, the band holds.
    for (const display_band start : {display_band::near, display_band::mid})
    {
        display_band band = start;
        band = select_display_band(18.5, bands, band);
        const display_band settled = band;
        for (int frame = 0; frame < 8; ++frame)
        {
            band = select_display_band(18.5, bands, band);
            CHECK(band == settled);
        }
        CHECK(settled == display_band::near);
    }
    CHECK(select_display_band(20.0, bands, display_band::near) == display_band::mid);

    // A scene file's negative margin loads as 0.
    const runtime::type_info* display = runtime::default_type_registry().find(std::string_view{"crowd_display"});
    REQUIRE(display != nullptr);
    const runtime::field_info* margin = display->find_field("margin");
    REQUIRE(margin != nullptr);
    runtime::crowd_display_component component;
    CHECK(margin->set(&component, runtime::field_value{-5.0f}, nullptr));
    CHECK(component.bands.margin == 0.0f);
    CHECK(margin->set(&component, runtime::field_value{1.5f}, nullptr));
    CHECK(component.bands.margin == doctest::Approx(1.5f));
}

TEST_CASE("crowd display: the component is registered under the name scene files use")
{
    const runtime::type_registry& registry = runtime::default_type_registry();
    const runtime::type_info* display = registry.find(std::string_view{"crowd_display"});
    REQUIRE(display != nullptr);
    for (const char* name : {"archetype",
                             "mid_distance",
                             "impostor_distance",
                             "max_distance",
                             "margin",
                             "mesh_offset",
                             "impostor_width",
                             "impostor_height",
                             "max_instances",
                             "near_material",
                             "mid_material",
                             "impostor_material"})
    {
        CHECK_MESSAGE(display->find_field(name) != nullptr, name);
    }
    const runtime::field_info* near_mesh = display->find_field("near_mesh");
    REQUIRE(near_mesh != nullptr);
    CHECK(near_mesh->asset_type == "mesh");
    const runtime::type_info* lane = registry.find(std::string_view{"crowd_lane"});
    REQUIRE(lane != nullptr);
    CHECK(lane->find_field("points") != nullptr);
}

TEST_CASE("crowd display: each agent is put in the band its distance from the active camera calls for")
{
    runtime::crowd::crowd_world crowds;
    runtime::engine_services services;
    services.crowds = &crowds;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    rendering_engine::camera_proxy eye;
    eye.world = core::math::translate(core::math::vec3{0.0f, 0.0f, 2.0f});
    const rendering_engine::camera_proxy_handle camera = world.create_camera(eye);
    REQUIRE(world.active_camera() == camera);

    const auto walkers = crowds.add_archetype(runtime::crowd::archetype{.name = "walker"});
    const auto runners = crowds.add_archetype(runtime::crowd::archetype{.name = "runner"});
    for (int index = 0; index < 3; ++index)
    {
        crowds.spawn(walkers, core::math::dvec3{5.0 + index, 0.0, 0.0});
    }
    for (int index = 0; index < 4; ++index)
    {
        crowds.spawn(walkers, core::math::dvec3{40.0 + index, 0.0, 0.0});
    }
    for (int index = 0; index < 5; ++index)
    {
        crowds.spawn(walkers, core::math::dvec3{0.0, 100.0 + index, 0.0});
    }
    crowds.spawn(walkers, core::math::dvec3{0.0, 0.0, 900.0});
    crowds.spawn(runners, core::math::dvec3{1.0, 1.0, 0.0});

    runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{"crowd"});
    runtime::crowd_display_component display;
    display.archetype = "walker";
    display.bands =
        runtime::crowd::display_bands{.mid_distance = 20.0f, .impostor_distance = 60.0f, .max_distance = 300.0f};
    auto* added = owner.add_component(std::move(display));
    REQUIRE(added != nullptr);
    added->extract(owner);
    CHECK(added->drawn(runtime::crowd::display_band::near) == 3);
    CHECK(added->drawn(runtime::crowd::display_band::mid) == 4);
    // Without an impostor material the farthest are not drawn.
    CHECK(added->drawn(runtime::crowd::display_band::impostor) == 0);

    // Every archetype; a promoted agent is its node's to draw.
    added->archetype.clear();
    added->extract(owner);
    CHECK(added->drawn(runtime::crowd::display_band::near) == 4);
    scenes.quit();
}

TEST_CASE("crowd display: an agent spawned into a despawned agent's slot starts with a heading and band of its own")
{
    runtime::crowd::crowd_world crowds;
    runtime::engine_services services;
    services.crowds = &crowds;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    rendering_engine::camera_proxy eye;
    eye.world = core::math::translate(core::math::vec3{0.0f, 0.0f, 2.0f});
    world.create_camera(eye);

    runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{"crowd"});
    runtime::crowd_display_component display;
    display.bands = runtime::crowd::display_bands{
        .mid_distance = 20.0f, .impostor_distance = 60.0f, .max_distance = 300.0f, .margin = 2.0f};
    auto* added = owner.add_component(std::move(display));
    REQUIRE(added != nullptr);

    // An agent in the mid band walks along -Y.
    const auto walkers = crowds.add_archetype(runtime::crowd::archetype{.name = "walker"});
    const runtime::crowd::agent_handle first = crowds.spawn(walkers, core::math::dvec3{30.0, 0.0, 0.0});
    REQUIRE(crowds.set_goal(first, core::math::dvec3{30.0, -25.0, 0.0}));
    crowds.update(0.5);
    added->extract(owner);
    CHECK(added->drawn(runtime::crowd::display_band::mid) == 1);
    REQUIRE(added->heading(first).has_value());
    CHECK(*added->heading(first) == doctest::Approx(-1.5707963f).epsilon(0.01));

    // Gone, and another agent standing still in its slot, within the margin
    // past the near band's edge: it faces +X and is near, as any new agent.
    REQUIRE(crowds.despawn(first));
    const runtime::crowd::agent_handle second = crowds.spawn(walkers, core::math::dvec3{21.0, 0.0, 0.0});
    REQUIRE(second.slot == first.slot);
    REQUIRE(second.generation != first.generation);
    added->extract(owner);
    CHECK(added->drawn(runtime::crowd::display_band::near) == 1);
    CHECK(added->drawn(runtime::crowd::display_band::mid) == 0);
    REQUIRE(added->heading(second).has_value());
    CHECK(*added->heading(second) == 0.0f);
    CHECK_FALSE(added->heading(first).has_value());
    scenes.quit();
}
