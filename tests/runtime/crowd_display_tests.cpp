// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/animation_texture.hpp>
#include <assets/gltf_importer.hpp>
#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/components/animated_instances_component.hpp>
#include <runtime/components/crowd_display_component.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/display_bands.hpp>
#include <runtime/crowd/gaits.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using runtime::crowd::display_band;
    using runtime::crowd::display_bands;
    using runtime::crowd::select_display_band;

    // The cook determinism fixture's skinned strip
    // (tests/fixtures/cook_determinism/content/models/strip.gltf) with a walk,
    // its root joint (node 1) carried a metre along X and half a metre along
    // Z over a second, and its "bend" and the walk baked in place: a gait
    // that stands and one that walks at sqrt(1.25) m/s.
    std::shared_ptr<const rendering_engine::gltf_model> walking_strip()
    {
        const std::filesystem::path path =
            std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/cook_determinism/content/models/strip.gltf";
        auto model = std::make_shared<rendering_engine::gltf_model>();
        model->document = assets::import_gltf(path);
        assets::gltf_animation walk;
        walk.name = "walk";
        assets::gltf_node_track root;
        root.node = 1;
        root.translation.keys = {{0.0f, core::math::vec3{0.0f, 0.0f, 0.0f}},
                                 {1.0f, core::math::vec3{1.0f, 0.0f, 0.5f}}};
        walk.tracks.push_back(root);
        model->document.animations.push_back(walk);
        return model;
    }

    std::shared_ptr<const assets::animation_texture> bake_gaits(const assets::gltf_document& document)
    {
        assets::animation_texture_source source;
        source.clips = {"bend", "walk"};
        source.in_place = true;
        std::string error;
        std::optional<assets::animation_texture> baked = assets::bake_animation_texture(source, document, &error);
        REQUIRE_MESSAGE(baked.has_value(), error);
        return std::make_shared<const assets::animation_texture>(std::move(*baked));
    }
} // namespace

TEST_CASE("crowd display: gaits read from text, the nearest by speed chosen with a margin against flicker")
{
    using runtime::crowd::gait;
    const std::vector<gait> gaits = runtime::crowd::parse_gaits(" idle=0, walk ,, =2, jog=3.5, crawl=-1, run=fast");
    REQUIRE(gaits.size() == 3);
    CHECK(gaits[0] == gait{.clip = "idle", .speed = 0.0f});
    CHECK(gaits[1] == gait{.clip = "walk"});
    CHECK(gaits[2] == gait{.clip = "jog", .speed = 3.5f});
    CHECK(runtime::crowd::format_gaits(gaits) == "idle=0, walk, jog=3.5");
    CHECK(runtime::crowd::parse_gaits(runtime::crowd::format_gaits(gaits)) == gaits);
    CHECK(runtime::crowd::parse_gaits("").empty());

    // Written and read in the C locale whatever the game's, every digit kept.
    {
        const tests::decimal_comma_locale comma;
        const std::vector<gait> exact{{.clip = "jog", .speed = 3.5f}, {.clip = "run", .speed = 1.2345678f}};
        const std::string text = runtime::crowd::format_gaits(exact);
        CHECK(text == "jog=3.5, run=1.2345678");
        CHECK(runtime::crowd::parse_gaits(text) == exact);
        // A comma parts two gaits, in every locale.
        const std::vector<gait> parted = runtime::crowd::parse_gaits("jog=3,5");
        REQUIRE(parted.size() == 2);
        CHECK(parted[0] == gait{.clip = "jog", .speed = 3.0f});
        CHECK(parted[1] == gait{.clip = "5"});
    }

    const std::vector<float> speeds{0.0f, 1.0f, 3.0f};
    constexpr std::size_t afresh = static_cast<std::size_t>(-1);
    CHECK(runtime::crowd::select_gait(0.2f, speeds, afresh) == 0);
    CHECK(runtime::crowd::select_gait(0.6f, speeds, afresh) == 1);
    CHECK(runtime::crowd::select_gait(2.2f, speeds, afresh) == 2);
    CHECK(runtime::crowd::select_gait(9.0f, speeds, afresh) == 2);
    // Between walk and jog (midpoint 2, margin 0.2): walk holds to 2.2, jog back to 1.8.
    CHECK(runtime::crowd::select_gait(2.1f, speeds, 1) == 1);
    CHECK(runtime::crowd::select_gait(2.25f, speeds, 1) == 2);
    CHECK(runtime::crowd::select_gait(1.9f, speeds, 2) == 2);
    CHECK(runtime::crowd::select_gait(1.75f, speeds, 2) == 1);
    CHECK(runtime::crowd::select_gait(1.0f, {}, 0) == 0);

    // A walking gait plays at the agent's pace within half and twice its own; a standing one as it is.
    CHECK(runtime::crowd::gait_rate(1.5f, 1.0f) == doctest::Approx(1.5f));
    CHECK(runtime::crowd::gait_rate(0.1f, 1.0f) == doctest::Approx(0.5f));
    CHECK(runtime::crowd::gait_rate(9.0f, 1.0f) == doctest::Approx(2.0f));
    CHECK(runtime::crowd::gait_rate(0.3f, 0.0f) == doctest::Approx(1.0f));
}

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
                             "impostor_material",
                             "near_gaits",
                             "near_fade"})
    {
        CHECK_MESSAGE(display->find_field(name) != nullptr, name);
    }
    const runtime::field_info* near_mesh = display->find_field("near_mesh");
    REQUIRE(near_mesh != nullptr);
    CHECK(near_mesh->asset_type == "mesh");
    const runtime::field_info* near_model = display->find_field("near_model");
    REQUIRE(near_model != nullptr);
    CHECK(near_model->asset_type == "model");
    const runtime::field_info* near_animation = display->find_field("near_animation");
    REQUIRE(near_animation != nullptr);
    CHECK(near_animation->asset_type == "animation_texture");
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

TEST_CASE("crowd display: near agents are animated copies playing the gait of their speed, facing their way")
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
    display.near_gaits = "walk, bend";
    auto* added = owner.add_component(std::move(display));
    REQUIRE(added != nullptr);
    const std::shared_ptr<const rendering_engine::gltf_model> model = walking_strip();
    const std::shared_ptr<const assets::animation_texture> texture = bake_gaits(model->document);
    added->set_near_sources(texture, model, "walking strip");

    const auto walkers = crowds.add_archetype(runtime::crowd::archetype{.name = "walker"});
    const runtime::crowd::agent_handle standing = crowds.spawn(walkers, core::math::dvec3{3.0, 0.0, 0.0});
    const runtime::crowd::agent_handle walking = crowds.spawn(walkers, core::math::dvec3{5.0, 0.0, 0.0});
    const runtime::crowd::agent_handle far = crowds.spawn(walkers, core::math::dvec3{40.0, 0.0, 0.0});
    REQUIRE(crowds.set_goal(walking, core::math::dvec3{5.0, 30.0, 0.0}));
    for (int step = 0; step < 4; ++step)
    {
        crowds.update(0.25);
    }
    added->extract(owner);

    const runtime::animated_instances_component* copies = added->near_instances();
    REQUIRE(copies != nullptr);
    REQUIRE(copies->texture() != nullptr);
    CHECK(copies->instance_count() == 2);
    CHECK(added->drawn(display_band::near) == 2);
    CHECK(added->drawn(display_band::mid) == 1);
    CHECK_FALSE(added->near_instance(far).has_value());
    REQUIRE(added->near_instance(standing).has_value());
    REQUIRE(added->near_instance(walking).has_value());
    const std::size_t bend = copies->find_clip("bend");
    const std::size_t walk = copies->find_clip("walk");

    // The standing agent stands in its gait, on its feet.
    const std::size_t still = *added->near_instance(standing);
    CHECK(copies->instance_clip(still) == bend);
    CHECK(copies->instance_speed(still) == doctest::Approx(1.0f));
    CHECK(copies->instance_placement(still).translation.x == doctest::Approx(3.0f));

    // The walker walks at the rate that keeps its feet with the ground, and
    // its copy faces the way it goes: the walk's travel turned onto +Y.
    const std::size_t moving = *added->near_instance(walking);
    const std::optional<runtime::crowd::agent_view> view = crowds.get(walking);
    REQUIRE(view.has_value());
    const float speed = std::sqrt(view->velocity.x * view->velocity.x + view->velocity.y * view->velocity.y);
    REQUIRE(speed > 1.0f);
    const float pace = core::math::length(copies->clip_velocity(walk));
    CHECK(pace == doctest::Approx(std::sqrt(1.25f)));
    CHECK(copies->instance_clip(moving) == walk);
    CHECK(copies->instance_speed(moving) == doctest::Approx(speed / pace).epsilon(0.03));
    const core::math::trs placement = copies->instance_placement(moving);
    CHECK(placement.translation.x == doctest::Approx(static_cast<float>(view->position.x)));
    CHECK(placement.translation.y == doctest::Approx(static_cast<float>(view->position.y)));
    const core::math::vec4 travel =
        core::math::to_mat4(placement) * core::math::vec4{copies->clip_velocity(walk), 0.0f};
    CHECK(travel.x == doctest::Approx(0.0f).epsilon(0.01));
    CHECK(travel.y == doctest::Approx(pace).epsilon(0.01));

    // Despawned, its copy goes, and the walker's copy takes its index.
    REQUIRE(crowds.despawn(standing));
    added->extract(owner);
    CHECK(copies->instance_count() == 1);
    REQUIRE(added->near_instance(walking).has_value());
    CHECK(*added->near_instance(walking) == 0);
    CHECK(copies->instance_clip(0) == walk);

    // Beyond the near band, the walker is a mid mesh and no copy.
    REQUIRE(crowds.place(walking, core::math::dvec3{30.0, 0.0, 0.0}));
    added->extract(owner);
    CHECK(copies->instance_count() == 0);
    CHECK_FALSE(added->near_instance(walking).has_value());
    CHECK(added->drawn(display_band::mid) == 2);

    // Without sources or fields, the near band draws its mesh again.
    added->set_near_sources(nullptr, nullptr);
    added->extract(owner);
    CHECK(added->near_instances() == nullptr);
    scenes.quit();
}

TEST_CASE("crowd display: the near band draws its mesh until its model and texture load, and when either fails")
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
    const auto walkers = crowds.add_archetype(runtime::crowd::archetype{.name = "walker"});
    const runtime::crowd::agent_handle near = crowds.spawn(walkers, core::math::dvec3{3.0, 0.0, 0.0});

    runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{"crowd"});
    auto* added = owner.add_component(runtime::crowd_display_component{});
    REQUIRE(added != nullptr);

    // Fields naming sources no engine loads here: the copies have nothing to draw with, so the mesh draws.
    added->near_model = "models/missing.gltf";
    added->near_animation = "animation/missing.animtex.json";
    added->extract(owner);
    const runtime::animated_instances_component* first = added->near_instances();
    REQUIRE(first != nullptr);
    CHECK(first->animation == "animation/missing.animtex.json");
    CHECK_FALSE(first->can_draw());
    CHECK(first->instance_count() == 0);
    CHECK_FALSE(added->near_instance(near).has_value());
    CHECK(added->drawn(display_band::near) == 1);

    // An edit of a field makes the copies again from it; clearing one goes back to the mesh alone.
    added->near_animation = "animation/other.animtex.json";
    added->extract(owner);
    REQUIRE(added->near_instances() != nullptr);
    CHECK(added->near_instances()->animation == "animation/other.animtex.json");
    added->near_model.clear();
    added->extract(owner);
    CHECK(added->near_instances() == nullptr);
    CHECK(added->drawn(display_band::near) == 1);

    // A model without a texture, or a texture of no clips: the mesh as well.
    const std::shared_ptr<const rendering_engine::gltf_model> model = walking_strip();
    added->set_near_sources(nullptr, model);
    added->extract(owner);
    CHECK(added->drawn(display_band::near) == 1);
    CHECK_FALSE(added->near_instance(near).has_value());
    auto empty = std::make_shared<assets::animation_texture>();
    added->set_near_sources(empty, model);
    added->extract(owner);
    CHECK(added->drawn(display_band::near) == 1);
    CHECK_FALSE(added->near_instance(near).has_value());

    // Both, and the agent is a copy.
    added->set_near_sources(bake_gaits(model->document), model);
    added->extract(owner);
    CHECK(added->near_instance(near).has_value());
    CHECK(added->drawn(display_band::near) == 1);
    scenes.quit();
}

TEST_CASE("crowd display: a promoted agent's copy goes, its node drawing it")
{
    runtime::crowd::crowd_world crowds;
    runtime::engine_services services;
    services.crowds = &crowds;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    services.scenes = &scenes;
    scenes.init();
    crowds.set_services(&services);
    rendering_engine::camera_proxy eye;
    eye.world = core::math::translate(core::math::vec3{0.0f, 0.0f, 2.0f});
    world.create_camera(eye);
    const auto walkers = crowds.add_archetype(runtime::crowd::archetype{.name = "walker"});
    const runtime::crowd::agent_handle first = crowds.spawn(walkers, core::math::dvec3{3.0, 0.0, 0.0});
    const runtime::crowd::agent_handle second = crowds.spawn(walkers, core::math::dvec3{4.0, 1.0, 0.0});

    runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{"crowd"});
    auto* added = owner.add_component(runtime::crowd_display_component{});
    REQUIRE(added != nullptr);
    const std::shared_ptr<const rendering_engine::gltf_model> model = walking_strip();
    added->set_near_sources(bake_gaits(model->document), model);
    added->extract(owner);
    REQUIRE(added->near_instances()->instance_count() == 2);

    REQUIRE(crowds.promote(first) != nullptr);
    added->extract(owner);
    CHECK(added->near_instances()->instance_count() == 1);
    CHECK_FALSE(added->near_instance(first).has_value());
    REQUIRE(added->near_instance(second).has_value());
    CHECK(*added->near_instance(second) == 0);

    // Demoted, it is a copy again.
    REQUIRE(crowds.demote(first));
    scenes.apply_deferred();
    added->extract(owner);
    CHECK(added->near_instances()->instance_count() == 2);
    CHECK(added->near_instance(first).has_value());
    crowds.set_services(nullptr);
    scenes.quit();
}

TEST_CASE("crowd display: a scene file saves and loads the near band's model, texture, gaits and fade")
{
    runtime::crowd::crowd_world crowds;
    runtime::engine_services services;
    services.crowds = &crowds;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& owner = scene.create_node(core::string_id{"crowd"});
    runtime::crowd_display_component display;
    display.near_model = "models/robot/robot.gltf";
    display.near_animation = "animation/robot_crowd.animtex.json";
    display.near_gaits = "idle, walk=1.25";
    display.near_fade = 0.4f;
    REQUIRE(owner.add_component(std::move(display)) != nullptr);

    const std::string saved = runtime::save_scene(scene).to_string();
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(saved);
    REQUIRE(document.has_value());
    runtime::node& holder = scene.create_node(core::string_id{"loaded"});
    runtime::instantiate(*document, holder);
    const runtime::crowd_display_component* loaded = nullptr;
    const auto find = [&](const auto& self, runtime::node& at) -> void
    {
        if (at.name().view() == "crowd" && &at != &owner)
        {
            loaded = at.get_component<runtime::crowd_display_component>();
        }
        for (runtime::node* child : at.children())
        {
            self(self, *child);
        }
    };
    find(find, holder);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->near_model == "models/robot/robot.gltf");
    CHECK(loaded->near_animation == "animation/robot_crowd.animtex.json");
    CHECK(loaded->near_gaits == "idle, walk=1.25");
    CHECK(loaded->near_fade == doctest::Approx(0.4f));

    // A clone keeps them.
    const runtime::crowd_display_component copy = loaded->clone();
    CHECK(copy.near_gaits == "idle, walk=1.25");
    CHECK(copy.near_fade == doctest::Approx(0.4f));
    scenes.quit();
}

TEST_CASE("crowd display: a moved and turned node's copies stand on their agents in the world and face their way")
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

    // The node 10 m along X, turned a quarter about Z: its copies are placed in its space, so its matrix is undone.
    runtime::node& owner = scenes.persistent_scene().create_node(core::string_id{"crowd"});
    owner.transform.set_position(core::math::dvec3{10.0, 0.0, 0.0});
    owner.transform.set_rotation(core::math::vec3{0.0f, 0.0f, 1.5707963f});
    auto* added = owner.add_component(runtime::crowd_display_component{});
    REQUIRE(added != nullptr);
    added->near_gaits = "walk, bend";
    const std::shared_ptr<const rendering_engine::gltf_model> model = walking_strip();
    added->set_near_sources(bake_gaits(model->document), model);

    const auto walkers = crowds.add_archetype(runtime::crowd::archetype{.name = "walker"});
    const runtime::crowd::agent_handle walking = crowds.spawn(walkers, core::math::dvec3{5.0, 0.0, 0.0});
    REQUIRE(crowds.set_goal(walking, core::math::dvec3{5.0, 30.0, 0.0}));
    for (int step = 0; step < 4; ++step)
    {
        crowds.update(0.25);
    }
    for (int frame = 0; frame < 2; ++frame)
    {
        // A second frame with the node moved again, which the copies follow.
        if (frame == 1)
        {
            owner.transform.set_position(core::math::dvec3{-4.0, 7.0, 0.0});
        }
        added->extract(owner);
        const runtime::animated_instances_component* copies = added->near_instances();
        REQUIRE(copies != nullptr);
        REQUIRE(added->near_instance(walking).has_value());
        const std::size_t copy = *added->near_instance(walking);
        const std::optional<runtime::crowd::agent_view> view = crowds.get(walking);
        REQUIRE(view.has_value());

        const core::math::mat4 placed = core::math::relative_to(owner.world_matrix(), core::math::dvec3{}) *
                                        core::math::to_mat4(copies->instance_placement(copy));
        const core::math::vec4 feet = placed * core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
        CHECK(feet.x == doctest::Approx(static_cast<float>(view->position.x)).epsilon(1e-4));
        CHECK(feet.y == doctest::Approx(static_cast<float>(view->position.y)).epsilon(1e-4));
        CHECK(feet.z == doctest::Approx(0.0f).epsilon(1e-4));
        const core::math::vec3 travel = copies->clip_velocity(copies->find_clip("walk"));
        const core::math::vec4 heading = placed * core::math::vec4{travel, 0.0f};
        CHECK(heading.x == doctest::Approx(0.0f).epsilon(0.01));
        CHECK(heading.y == doctest::Approx(core::math::length(travel)).epsilon(0.01));
    }
    scenes.quit();
}
