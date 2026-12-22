// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/math/constants.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/camera/orthographic_camera.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/lighting/ambient_light.hpp>
#include <rendering_engine/lighting/directional_light.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/lighting/rect_light.hpp>
#include <rendering_engine/lighting/spot_light.hpp>
#include <rendering_engine/lighting/tube_light.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/vehicle_component.hpp>
#include <runtime/components/wind_component.hpp>
#include <runtime/components/wind_zone_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_material.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// The registry's field model (native copies, fields held as a shared resource, handle fields, lists of points)
// and, through it, the clone, save and load of every built-in component. The built-in components reach the
// engine as they attach, so those cases construct a runtime::engine without initialising it — no window, GPU
// device, audio device or physics system comes up — and bring up only its scenes (and its script host, for a
// scripted behaviour).

namespace
{
    // A resource a field holds by shared pointer, named in files by its text.
    struct shared_resource
    {
        std::string key;
    };

    // How many resources resolve_resource made: a clone must make none.
    int g_resolved = 0;

    std::optional<std::shared_ptr<shared_resource>> resolve_resource(const std::string& key)
    {
        if (key == "missing")
        {
            return std::nullopt;
        }
        ++g_resolved;
        return key.empty() ? nullptr : std::make_shared<shared_resource>(shared_resource{key});
    }

    // A component with a field held as a shared resource, a handle field, a list of points, and a field set
    // through accessors that runs only while a flag is up.
    struct resource_component
    {
        std::shared_ptr<shared_resource> resource;
        std::shared_ptr<const int> opaque;
        std::vector<core::math::vec3> points;
        bool has_extra{false};
        float extra{0.0f};
        bool copyable{true};
    };

    struct scene_fixture
    {
        scene_fixture()
        {
            scene.init();
        }

        ~scene_fixture()
        {
            scene.quit();
        }

        scene_fixture(const scene_fixture&) = delete;
        scene_fixture& operator=(const scene_fixture&) = delete;

        runtime::scene scene;
    };

    // An engine constructed but not initialised, with its scenes up (and its script host, for a scripted
    // behaviour): what a built-in component reaches as it attaches.
    struct engine_fixture
    {
        engine_fixture()
        {
            engine.scripts->init(engine.services());
            engine.scenes->init();
        }

        ~engine_fixture()
        {
            engine.scenes->quit();
            engine.scripts->quit();
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;

        runtime::scene& scene()
        {
            return engine.scenes->persistent_scene();
        }

        runtime::engine engine{runtime::engine_settings{}};
    };

    // The component entries @p target saves as.
    nlohmann::json saved_components(runtime::node& target)
    {
        const nlohmann::json document = nlohmann::json::parse(runtime::save_subtree(target).to_string());
        return document["nodes"][0]["components"];
    }

    // Saves @p source, loads it under the scene root, and checks that the copy saves the same; then clones it
    // and checks the same of the clone. Returns the saved entries.
    nlohmann::json check_round_trip(runtime::scene& scene, runtime::node& source)
    {
        const runtime::prefab_document saved = runtime::save_subtree(source);
        const nlohmann::json entries = saved_components(source);
        for (const nlohmann::json& entry : entries)
        {
            CHECK_MESSAGE(!entry.contains("placeholder"), entry.dump());
        }

        const auto parsed = runtime::scene_document::parse(saved.to_string());
        REQUIRE(parsed.has_value());
        const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, scene.root);
        REQUIRE(loaded.size() == 1);
        CHECK(saved_components(*loaded.front()) == entries);

        runtime::node& copy = scene.clone(source);
        CHECK(saved_components(copy) == entries);
        return entries;
    }

    constexpr const char* k_property_script = R"(
local tuned = {
    properties = {
        speed = 1.5,
        label = "default",
        offset = vec3(0, 0, 0),
    },
}

return tuned
)";
} // namespace

REFLECT_TYPES()
{
    registry.register_component<resource_component>("test_resource")
        .field(
            "resource",
            [](const resource_component& c) { return c.resource; },
            [](resource_component& c, std::shared_ptr<shared_resource> value) { c.resource = std::move(value); },
            [](const std::shared_ptr<shared_resource>& value) { return value != nullptr ? value->key : std::string{}; },
            resolve_resource)
        .asset("resource")
        .handle(
            "opaque",
            [](const resource_component& c) { return c.opaque; },
            [](resource_component& c, std::shared_ptr<const int> value) { c.opaque = std::move(value); })
        .field("points", &resource_component::points)
        .field("has_extra", &resource_component::has_extra)
        .field(
            "extra",
            [](const resource_component& c) { return c.extra; },
            [](resource_component& c, float value) { c.extra = value; })
        .when([](const resource_component& c) { return c.has_extra; })
        .uncopyable_reason([](const resource_component& c) -> std::string
                           { return c.copyable ? "" : "the test says it cannot be copied"; });
}

TEST_CASE("reflection: a clone shares a field held as a resource, copies handles, and resolves nothing")
{
    scene_fixture fixture;
    runtime::node& source = fixture.scene.create_node(core::string_id{"source"});
    resource_component original;
    original.resource = std::make_shared<shared_resource>(shared_resource{"stone"});
    original.opaque = std::make_shared<const int>(7);
    original.points = {{1.0f, 2.0f, 3.0f}, {-0.5f, 0.25f, 1.0f / 3.0f}};
    original.has_extra = true;
    original.extra = 0.75f;
    source.add_component(original);

    g_resolved = 0;
    runtime::node& copy = fixture.scene.clone(source);
    const resource_component* cloned = copy.get_component<resource_component>();
    REQUIRE(cloned != nullptr);
    CHECK(cloned->resource == original.resource);
    CHECK(cloned->opaque == original.opaque);
    CHECK(cloned->points == original.points);
    CHECK(cloned->has_extra);
    CHECK(cloned->extra == 0.75f);
    CHECK(g_resolved == 0);
}

TEST_CASE("reflection: a handle field is neither saved nor loaded, and a resource field resolves on load")
{
    scene_fixture fixture;
    runtime::node& source = fixture.scene.create_node(core::string_id{"source"});
    resource_component original;
    original.resource = std::make_shared<shared_resource>(shared_resource{"stone"});
    original.opaque = std::make_shared<const int>(7);
    original.points = {{1.0f, 2.0f, 3.0f}};
    source.add_component(original);

    const nlohmann::json entries = saved_components(source);
    REQUIRE(entries.size() == 1);
    const nlohmann::json& fields = entries[0]["fields"];
    CHECK(fields["resource"] == "stone");
    CHECK_FALSE(fields.contains("opaque"));
    CHECK_FALSE(fields.contains("extra"));
    CHECK(fields["points"] == nlohmann::json::parse("[[1, 2, 3]]"));

    g_resolved = 0;
    const auto parsed = runtime::scene_document::parse(runtime::save_subtree(source).to_string());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene.root);
    REQUIRE(loaded.size() == 1);
    const resource_component* restored = loaded.front()->get_component<resource_component>();
    REQUIRE(restored != nullptr);
    REQUIRE(restored->resource != nullptr);
    CHECK(restored->resource != original.resource);
    CHECK(restored->resource->key == "stone");
    CHECK(restored->opaque == nullptr);
    CHECK(restored->points == original.points);
    CHECK(g_resolved == 1);
}

TEST_CASE("reflection: an unregistered type is found neither by name nor by type, and its name is free again")
{
    runtime::type_registry registry;
    registry.register_component<resource_component>("test_unregistered");
    REQUIRE(registry.find("test_unregistered") != nullptr);
    const std::size_t registered = registry.types().size();

    CHECK(registry.unregister("test_unregistered"));
    CHECK_FALSE(registry.unregister("test_unregistered"));
    CHECK(registry.find("test_unregistered") == nullptr);
    CHECK(registry.find(std::type_index{typeid(resource_component)}) == nullptr);
    CHECK(registry.types().size() == registered - 1);

    registry.register_component<resource_component>("test_registered_again");
    const runtime::type_info* again = registry.find(std::type_index{typeid(resource_component)});
    REQUIRE(again != nullptr);
    CHECK(again->name == "test_registered_again");
}

TEST_CASE("reflection: a component that cannot be copied is left off the clone")
{
    scene_fixture fixture;
    runtime::node& source = fixture.scene.create_node(core::string_id{"source"});
    resource_component original;
    original.copyable = false;
    source.add_component(original);

    runtime::node& copy = fixture.scene.clone(source);
    CHECK_FALSE(copy.has_component<resource_component>());
}

TEST_CASE("reflection: every built-in component type is registered under its scene-file name")
{
    const runtime::type_registry& registry = runtime::default_type_registry();
    const std::vector<std::pair<const char*, std::type_index>> expected = {
        {"camera", typeid(runtime::camera_component)},
        {"light", typeid(runtime::light_component)},
        {"mesh", typeid(runtime::mesh_component)},
        {"renderable", typeid(runtime::renderable_component)},
        {"ui_element", typeid(runtime::ui_element_component)},
        {"animator", typeid(runtime::animator_component)},
        {"rigidbody", typeid(runtime::rigidbody_component)},
        {"collider", typeid(runtime::collider_component)},
        {"character_controller", typeid(runtime::character_controller_component)},
        {"joint", typeid(runtime::joint_component)},
        {"ragdoll", typeid(runtime::ragdoll_component)},
        {"vehicle", typeid(runtime::vehicle_component)},
        {"audio_source", typeid(runtime::audio_source_component)},
        {"audio_listener", typeid(runtime::audio_listener_component)},
        {"wind", typeid(runtime::wind_component)},
        {"wind_zone", typeid(runtime::wind_zone_component)},
        {"lua_behavior", typeid(runtime::lua_behavior)},
    };
    for (const auto& [name, type] : expected)
    {
        const runtime::type_info* by_name = registry.find(name);
        REQUIRE_MESSAGE(by_name != nullptr, name);
        CHECK(registry.find(type) == by_name);
    }
}

TEST_CASE("reflection: every built-in component saves, loads and clones to the same fields")
{
    namespace re = rendering_engine;
    using builder = std::function<void(runtime::node&)>;
    const std::vector<std::pair<const char*, builder>> cases = {
        {"perspective camera",
         [](runtime::node& n)
         {
             auto perspective = std::make_unique<re::perspective_camera>(1.1f, 1.5f, 0.25f, 300.0f);
             perspective->set_infinite_far(true);
             runtime::camera_component camera{std::move(perspective)};
             camera.get()->set_priority(3);
             camera.get()->set_main(true);
             camera.offset().set_position(core::math::vec3{0.5f, 1.0f, -2.0f});
             camera.offset().set_quaternion_exact(core::math::quat{0.5f, 0.5f, 0.5f, 0.5f});
             camera.offset().set_scale(core::math::vec3{1.0f, 2.0f, 1.0f});
             re::lens_settings lens{};
             lens.depth_of_field = true;
             lens.focus_distance = 4.5f;
             lens.aperture = 1.4f;
             lens.focal_length = 85.0f;
             lens.blade_count = 6;
             lens.blade_rotation = 0.25f;
             lens.lens_flare = 0.8f;
             lens.chromatic_aberration = 0.004f;
             lens.vignette = 0.3f;
             lens.film_grain = 0.2f;
             lens.sharpen = 0.6f;
             camera.get()->set_lens(lens);
             n.add_component(std::move(camera));
         }},
        {"orthographic camera",
         [](runtime::node& n)
         {
             auto ortho = std::make_unique<re::orthographic_camera>();
             ortho->set_x_magnification(4.0f);
             ortho->set_y_magnification(2.5f);
             ortho->set_near_clip(0.5f);
             ortho->set_far_clip(64.0f);
             n.add_component(runtime::camera_component{std::move(ortho)});
         }},
        {"ambient light",
         [](runtime::node& n)
         {
             auto light = std::make_unique<re::ambient_light>();
             light->color = core::math::vec3{0.1f, 0.2f, 0.3f};
             light->intensity = 0.4f;
             n.add_component(runtime::light_component{std::move(light)});
         }},
        {"directional light",
         [](runtime::node& n)
         {
             auto light = std::make_unique<re::directional_light>();
             light->intensity = 3.0f;
             light->cast_shadow = true;
             n.add_component(runtime::light_component{std::move(light)});
         }},
        {"point light",
         [](runtime::node& n)
         {
             auto light = std::make_unique<re::point_light>();
             light->range = 12.0f;
             light->constant_attenuation = 0.5f;
             light->linear_attenuation = 0.125f;
             light->quadratic_attenuation = 0.0625f;
             light->cast_shadow = true;
             n.add_component(runtime::light_component{std::move(light)});
         }},
        {"spot light",
         [](runtime::node& n)
         {
             auto light = std::make_unique<re::spot_light>();
             light->color = core::math::vec3{1.0f, 0.5f, 0.25f};
             light->range = 20.0f;
             light->inner_angle = 0.25f;
             light->outer_angle = 0.5f;
             light->cast_shadow = true;
             n.add_component(runtime::light_component{std::move(light)});
         }},
        {"empty mesh", [](runtime::node& n) { n.add_component(runtime::mesh_component{}); }},
        {"empty renderable", [](runtime::node& n) { n.add_component(runtime::renderable_component{}); }},
        {"empty ui element", [](runtime::node& n) { n.add_component(runtime::ui_element_component{}); }},
        {"empty animator", [](runtime::node& n) { n.add_component(runtime::animator_component{}); }},
        {"dynamic rigidbody",
         [](runtime::node& n)
         {
             runtime::physics::rigidbody_settings settings;
             settings.mass = 2.5f;
             settings.friction = 0.25f;
             settings.restitution = 0.5f;
             settings.linear_damping = 0.125f;
             settings.angular_damping = 0.75f;
             settings.gravity_scale = 0.5f;
             runtime::rigidbody_component body{settings};
             body.set_linear_velocity(core::math::vec3{1.0f, 2.0f, 3.0f});
             body.set_angular_velocity(core::math::vec3{0.0f, 0.5f, 0.0f});
             n.add_component(std::move(body));
         }},
        {"kinematic rigidbody",
         [](runtime::node& n)
         {
             runtime::physics::rigidbody_settings settings;
             settings.type = runtime::physics::body_type::kinematic_body;
             n.add_component(runtime::rigidbody_component{settings});
         }},
        {"box collider",
         [](runtime::node& n)
         {
             runtime::physics::collider_settings settings;
             settings.fit_to_mesh = false;
             settings.half_extents = core::math::vec3{1.0f, 2.0f, 0.5f};
             settings.center = core::math::vec3{0.0f, 1.0f, 0.0f};
             settings.is_trigger = true;
             n.add_component(runtime::collider_component{settings});
         }},
        {"capsule collider",
         [](runtime::node& n)
         {
             runtime::physics::collider_settings settings;
             settings.shape = runtime::physics::collider_shape::capsule;
             settings.fit_to_mesh = false;
             settings.radius = 0.25f;
             settings.half_height = 0.75f;
             n.add_component(runtime::collider_component{settings});
         }},
        {"convex hull collider",
         [](runtime::node& n)
         {
             n.add_component(runtime::collider_component::convex_hull(
                 {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f / 3.0f}}));
         }},
        {"character controller",
         [](runtime::node& n)
         {
             runtime::physics::character_settings settings;
             settings.radius = 0.4f;
             settings.height = 2.0f;
             settings.max_slope_angle = 30.0f;
             settings.step_height = 0.25f;
             settings.stick_to_floor = 0.75f;
             settings.mass = 90.0f;
             settings.push_strength = 250.0f;
             settings.gravity_scale = 1.5f;
             settings.layer = 4;
             n.add_component(runtime::character_controller_component{settings});
         }},
        {"limited, motorised hinge joint",
         [](runtime::node& n)
         {
             runtime::physics::joint_settings settings;
             settings.type = runtime::physics::joint_type::hinge;
             settings.connected = "door frame";
             settings.anchor = {-0.5f, 0.0f, 1.0f};
             settings.axis = {0.0f, 0.0f, 1.0f};
             settings.normal = {0.0f, 1.0f, 0.0f};
             settings.limits_enabled = true;
             settings.limit_min = -100.0f;
             settings.limit_max = 5.0f;
             settings.limit_spring_frequency = 4.0f;
             settings.limit_spring_damping = 0.5f;
             settings.motor = runtime::physics::motor_mode::position;
             settings.motor_target = -45.0f;
             settings.motor_max_torque = 300.0f;
             settings.motor_frequency = 3.0f;
             settings.motor_damping = 0.8f;
             n.add_component(runtime::joint_component{settings});
         }},
        {"distance joint with a connected anchor",
         [](runtime::node& n)
         {
             runtime::physics::joint_settings settings;
             settings.type = runtime::physics::joint_type::distance;
             settings.connected = "link 3";
             settings.anchor = {0.0f, 0.0f, 0.25f};
             settings.auto_connected_anchor = false;
             settings.connected_anchor = {0.0f, 0.0f, -0.25f};
             settings.collide_connected = true;
             settings.min_distance = 0.0f;
             settings.max_distance = 0.1f;
             n.add_component(runtime::joint_component{settings});
         }},
        {"cone joint",
         [](runtime::node& n)
         {
             runtime::physics::joint_settings settings;
             settings.type = runtime::physics::joint_type::cone;
             settings.axis = {0.0f, 0.0f, -1.0f};
             settings.cone_angle_y = 20.0f;
             settings.cone_angle_z = 35.0f;
             settings.twist_min = -10.0f;
             settings.twist_max = 15.0f;
             settings.motor = runtime::physics::motor_mode::velocity;
             settings.motor_target_angular_velocity = {0.0f, 10.0f, 0.0f};
             n.add_component(runtime::joint_component{settings});
         }},
        {"six-DOF joint",
         [](runtime::node& n)
         {
             runtime::physics::joint_settings settings;
             settings.type = runtime::physics::joint_type::six_dof;
             settings.linear_min = {-1.0f, 0.0f, 0.0f};
             settings.linear_max = {1.0f, 0.0f, 0.0f};
             settings.angular_min = {0.0f, -10.0f, -20.0f};
             settings.angular_max = {0.0f, 10.0f, 20.0f};
             settings.free_axes = runtime::physics::joint_axis::rotation_x;
             settings.motor = runtime::physics::motor_mode::position;
             settings.motor_target_position = {0.5f, 0.0f, 0.0f};
             settings.motor_target_rotation = core::math::quat{0.9238795f, 0.3826834f, 0.0f, 0.0f};
             settings.motor_max_force = 2000.0f;
             n.add_component(runtime::joint_component{settings});
         }},
        {"vehicle with three axles and a manual gearbox",
         [](runtime::node& n)
         {
             runtime::physics::vehicle_settings settings;
             runtime::physics::vehicle_axle middle = runtime::physics::default_rear_axle();
             middle.position = {0.0f, 0.9f, 0.1f};
             middle.wheel_radius = 0.5f;
             middle.left_wheel = "middle left";
             middle.right_wheel = "middle right";
             settings.axles.insert(settings.axles.begin() + 1, middle);
             settings.transmission = runtime::physics::transmission_mode::manual;
             settings.gear_ratios = {4.0f, 2.5f, 1.5f, 1.0f, 0.8f, 0.7f};
             settings.cast = runtime::physics::wheel_cast::ray;
             settings.max_pitch_roll_angle = 45.0f;
             n.add_component(runtime::vehicle_component{settings});
         }},
        {"stereo audio source",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.gain = 0.5f;
             settings.pitch = 1.25f;
             settings.loop = true;
             settings.pan = -0.25f;
             settings.bus = "music";
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"audio source that follows the wind",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.wind_gain = 0.75f;
             settings.wind_parameter = "gale";
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"spatial audio source",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.spatial = true;
             settings.play_on_attach = true;
             settings.min_distance = 2.0f;
             settings.max_distance = 40.0f;
             settings.rolloff = 0.5f;
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"inverse-curve audio source",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.spatial = true;
             settings.curve = core::audio_distance_curve::inverse;
             settings.rolloff = 2.0f;
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"custom-curve audio source",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.spatial = true;
             settings.curve = core::audio_distance_curve::custom;
             settings.curve_points = {{0.0f, 1.0f}, {5.0f, 0.5f}, {20.0f, 0.0f}};
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"occluded audio source",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.spatial = true;
             settings.occlusion_gain_db = -18.0f;
             settings.occlusion_cutoff = 600.0f;
             settings.occlusion_radius = 0.5f;
             settings.occlusion_layers = 0x0fu;
             settings.occlusion_time = 0.25f;
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"unoccluded audio source",
         [](runtime::node& n)
         {
             runtime::audio_source_component::config settings;
             settings.spatial = true;
             settings.occlusion = false;
             n.add_component(runtime::audio_source_component{settings});
         }},
        {"audio listener", [](runtime::node& n) { n.add_component(runtime::audio_listener_component{}); }},
        {"box reverb zone",
         [](runtime::node& n)
         {
             runtime::audio_reverb_zone_component::config settings;
             settings.half_extents = {3.0f, 4.0f, 2.5f};
             settings.blend_distance = 1.5f;
             settings.preset = runtime::reverb_preset::cave;
             settings.bus = "music";
             n.add_component(runtime::audio_reverb_zone_component{settings});
         }},
        {"custom sphere reverb zone",
         [](runtime::node& n)
         {
             runtime::audio_reverb_zone_component::config settings;
             settings.shape = runtime::reverb_zone_shape::sphere;
             settings.radius = 7.0f;
             settings.preset = runtime::reverb_preset::custom;
             settings.custom = {0.6f, 0.4f, 0.2f};
             n.add_component(runtime::audio_reverb_zone_component{settings});
         }},
    };

    for (const auto& [name, build] : cases)
    {
        CAPTURE(name);
        engine_fixture fixture;
        runtime::node& source = fixture.scene().create_node(core::string_id{"source"});
        build(source);
        const nlohmann::json entries = check_round_trip(fixture.scene(), source);
        CHECK(entries.size() == 1);
    }
}

TEST_CASE("reflection: a collider saves its layer and its physics material's path, and loads them back")
{
    tests::temporary_directory content;
    const std::filesystem::path ice =
        content.write_file("ice.physmat.json", R"({"friction": 0.02, "friction_combine": "minimum"})");
    engine_fixture fixture;
    runtime::node& source = fixture.scene().create_node(core::string_id{"floor"});
    runtime::collider_component collider = runtime::collider_component::box(core::math::vec3{2.0f, 2.0f, 0.5f});
    collider.set_layer(5);
    collider.set_material(runtime::physics::load_material(ice));
    REQUIRE(collider.material() != nullptr);
    source.add_component(std::move(collider));

    const nlohmann::json entries = check_round_trip(fixture.scene(), source);
    REQUIRE(entries.size() == 1);
    const nlohmann::json& fields = entries.front();
    CAPTURE(fields.dump());
    CHECK(fields.dump().find("ice.physmat.json") != std::string::npos);
    CHECK(fields.dump().find("\"layer\":5") != std::string::npos);

    // A material made in code has no path, so the collider saves none.
    runtime::node& coded = fixture.scene().create_node(core::string_id{"coded"});
    runtime::collider_component made = runtime::collider_component::box(core::math::vec3{1.0f, 1.0f, 1.0f});
    made.set_material(runtime::physics::make_material({}));
    coded.add_component(std::move(made));
    CHECK(runtime::save_subtree(coded).to_string().find("physmat") == std::string::npos);
}

TEST_CASE("reflection: a ragdoll saves its asset's path and its settings, and loads them back")
{
    tests::temporary_directory content;
    const std::filesystem::path figure = content.write_file(
        "figure.ragdoll.json", R"({"parts": [{"joint": "hips", "shape": "sphere", "radius": 0.2, "mass": 10}]})");
    engine_fixture fixture;
    runtime::node& source = fixture.scene().create_node(core::string_id{"figure"});
    runtime::ragdoll_component ragdoll{runtime::physics::load_ragdoll(figure)};
    REQUIRE(ragdoll.ragdoll() != nullptr);
    ragdoll.set_mode(runtime::physics::ragdoll_mode::powered);
    ragdoll.set_pinned(true);
    ragdoll.set_motor_frequency(12.0f);
    ragdoll.set_motor_max_torque(150.0f);
    ragdoll.set_layer(3);
    source.add_component(std::move(ragdoll));

    const nlohmann::json entries = check_round_trip(fixture.scene(), source);
    REQUIRE(entries.size() == 1);
    const std::string fields = entries.front().dump();
    CAPTURE(fields);
    CHECK(fields.find("figure.ragdoll.json") != std::string::npos);
    CHECK(fields.find("\"powered\"") != std::string::npos);
    CHECK(fields.find("\"pinned\":true") != std::string::npos);
    CHECK(fields.find("\"layer\":3") != std::string::npos);

    // Kinematic, the motors' settings are not saved; a ragdoll made in code has no path to save.
    runtime::node& coded = fixture.scene().create_node(core::string_id{"coded"});
    coded.add_component(runtime::ragdoll_component{runtime::physics::make_ragdoll({})});
    const std::string saved = runtime::save_subtree(coded).to_string();
    CHECK(saved.find("ragdoll.json") == std::string::npos);
    CHECK(saved.find("motor_frequency") == std::string::npos);
}

TEST_CASE("reflection: a clone of a light keeps every setting of its kind")
{
    engine_fixture fixture;
    runtime::node& source = fixture.scene().create_node(core::string_id{"lamp"});
    auto spot = std::make_unique<rendering_engine::spot_light>();
    spot->color = core::math::vec3{0.25f, 0.5f, 1.0f};
    spot->intensity = 4.0f;
    spot->range = 9.0f;
    spot->linear_attenuation = 0.2f;
    spot->inner_angle = 0.3f;
    spot->outer_angle = 0.6f;
    spot->cast_shadow = true;
    source.add_component(runtime::light_component{std::move(spot)});

    runtime::node& copy = fixture.scene().clone(source);
    const runtime::light_component* light = copy.get_component<runtime::light_component>();
    REQUIRE(light != nullptr);
    const auto* cloned = dynamic_cast<const rendering_engine::spot_light*>(light->get());
    REQUIRE(cloned != nullptr);
    CHECK(cloned->color == core::math::vec3{0.25f, 0.5f, 1.0f});
    CHECK(cloned->intensity == 4.0f);
    CHECK(cloned->range == 9.0f);
    CHECK(cloned->linear_attenuation == 0.2f);
    CHECK(cloned->inner_angle == 0.3f);
    CHECK(cloned->outer_angle == 0.6f);
    CHECK(cloned->cast_shadow);
}

TEST_CASE("reflection: each area light saves its kind and fields, and loads and saves again byte for byte")
{
    engine_fixture fixture;
    runtime::scene& scene = fixture.scene();

    auto rect = std::make_unique<rendering_engine::rect_light>();
    rect->color = core::math::vec3{1.0f, 0.8f, 0.6f};
    rect->intensity = 3.0f;
    rect->width = 2.0f;
    rect->height = 0.5f;
    rect->two_sided = true;
    rect->range = 6.0f;
    runtime::node& panel = scene.create_node(core::string_id{"panel"});
    panel.add_component(runtime::light_component{std::move(rect)});

    auto disc = std::make_unique<rendering_engine::disc_light>();
    disc->radius = 0.25f;
    disc->range = 5.0f;
    runtime::node& lamp = scene.create_node(core::string_id{"lamp"});
    lamp.add_component(runtime::light_component{std::move(disc)});

    auto tube = std::make_unique<rendering_engine::tube_light>();
    tube->length = 1.5f;
    tube->radius = 0.02f;
    tube->range = 4.0f;
    runtime::node& neon = scene.create_node(core::string_id{"neon"});
    neon.add_component(runtime::light_component{std::move(tube)});

    const nlohmann::json rect_fields = check_round_trip(scene, panel)[0]["fields"];
    CHECK(rect_fields["kind"] == "rect");
    CHECK(rect_fields["width"] == 2.0);
    CHECK(rect_fields["height"] == 0.5);
    CHECK(rect_fields["two_sided"] == true);
    CHECK(rect_fields["range"] == 6.0);
    CHECK_FALSE(rect_fields.contains("radius"));
    CHECK(rect_fields["cast_shadow"] == false);
    CHECK_FALSE(rect_fields.contains("constant_attenuation"));

    const nlohmann::json disc_fields = check_round_trip(scene, lamp)[0]["fields"];
    CHECK(disc_fields["kind"] == "disc");
    CHECK(disc_fields["radius"] == 0.25);
    CHECK(disc_fields["two_sided"] == false);
    CHECK_FALSE(disc_fields.contains("width"));
    CHECK_FALSE(disc_fields.contains("length"));

    const nlohmann::json tube_fields = check_round_trip(scene, neon)[0]["fields"];
    CHECK(tube_fields["kind"] == "tube");
    CHECK(tube_fields["length"] == 1.5);
    CHECK(tube_fields["radius"] == doctest::Approx(0.02));
    CHECK(tube_fields["range"] == 4.0);
    CHECK_FALSE(tube_fields.contains("two_sided"));

    // Each prints back unchanged through a load.
    for (runtime::node* source : {&panel, &lamp, &neon})
    {
        const std::string first = runtime::save_subtree(*source).to_string();
        const auto parsed = runtime::scene_document::parse(first);
        REQUIRE(parsed.has_value());
        const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, scene.root);
        REQUIRE(loaded.size() == 1);
        CHECK(runtime::save_subtree(*loaded.front()).to_string() == first);
    }
}

TEST_CASE("reflection: a clone of an animator shares its rig and copies its state machine")
{
    engine_fixture fixture;
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{runtime::animation::skeleton_joint{}});
    auto clip = std::make_shared<const runtime::animation::animation_clip>(
        "idle", std::vector<runtime::animation::joint_track>{});
    runtime::animator_component animator{skeleton, {clip}};
    REQUIRE(animator.add_state("idle", 0));
    REQUIRE(animator.add_state("rest", 0, runtime::playback::once));
    REQUIRE(animator.add_transition("idle", "tired", "rest", 0.0f));
    REQUIRE(animator.set_state("idle"));

    runtime::node& source = fixture.scene().create_node(core::string_id{"rigged"});
    source.add_component(std::move(animator));

    runtime::node& copy = fixture.scene().clone(source);
    runtime::animator_component* cloned = copy.get_component<runtime::animator_component>();
    REQUIRE(cloned != nullptr);
    CHECK(cloned->skeleton() == skeleton);
    REQUIRE(cloned->clips().size() == 1);
    CHECK(cloned->clips().front() == clip);
    CHECK(cloned->current_state() == "idle");
    CHECK(cloned->trigger("tired"));
    CHECK(cloned->current_state() == "rest");

    // A populated animator has no data form yet: a save keeps it as a placeholder.
    CHECK(saved_components(source)[0].contains("placeholder"));
}

TEST_CASE("reflection: a clone of a scripted behaviour runs the same script with the same property values")
{
    tests::temporary_directory directory;
    const std::string script = directory.write_file("tuned.lua", k_property_script).string();

    engine_fixture fixture;
    runtime::node& source = fixture.scene().create_node(core::string_id{"tuned"});
    auto* original = runtime::add_behavior<runtime::lua_behavior>(source, *fixture.engine.scripts, script);
    REQUIRE(original != nullptr);
    REQUIRE(original->is_loaded());
    REQUIRE(original->set_property("speed", runtime::field_value{4.25f}));
    REQUIRE(original->set_property("label", runtime::field_value{std::string{"tuned"}}));
    REQUIRE(original->set_property("offset", runtime::field_value{core::math::vec3{1.0f, 2.0f, 3.0f}}));

    runtime::node& copy = fixture.scene().clone(source);
    const runtime::behavior_component* holder = copy.get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    REQUIRE(holder->size() == 1);
    const auto* cloned = dynamic_cast<const runtime::lua_behavior*>(holder->at(0));
    REQUIRE(cloned != nullptr);
    CHECK(cloned != original);
    CHECK(cloned->script() == original->script());
    CHECK(saved_components(copy) == saved_components(source));
    const std::optional<runtime::field_value> speed = cloned->property("speed");
    REQUIRE(speed.has_value());
    CHECK(std::get<float>(*speed) == 4.25f);

    // A load into the same scene, through the same services, gives the same behaviour.
    const auto parsed = runtime::scene_document::parse(runtime::save_subtree(source).to_string());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene().root);
    REQUIRE(loaded.size() == 1);
    CHECK(saved_components(*loaded.front()) == saved_components(copy));
}

TEST_CASE("reflection: a perspective camera saves its lens and a load holds it to its range; an orthographic one none")
{
    engine_fixture fixture;
    runtime::camera_component camera{std::make_unique<rendering_engine::perspective_camera>(1.0f, 1.5f)};
    rendering_engine::lens_settings lens{};
    lens.depth_of_field = true;
    lens.focus_distance = 3.0f;
    lens.aperture = 2.0f;
    lens.focal_length = 135.0f;
    lens.blade_count = 7;
    lens.blade_rotation = core::math::pi / 6.0f;
    camera.get()->set_lens(lens);
    runtime::node& eye = fixture.scene().create_node(core::string_id{"eye"});
    eye.add_component(std::move(camera));

    const nlohmann::json fields = check_round_trip(fixture.scene(), eye)[0]["fields"];
    CAPTURE(fields.dump());
    CHECK(fields["depth_of_field"] == true);
    CHECK(fields["focus_distance"] == 3.0);
    CHECK(fields["aperture"] == 2.0);
    CHECK(fields["focal_length"] == 135.0);
    CHECK(fields["blade_count"] == 7);
    CHECK(fields["blade_rotation"].get<double>() == doctest::Approx(core::math::pi / 6.0));

    // A load holds a setting to the lens's range, as camera::set_lens does.
    const std::string saved = runtime::save_subtree(eye).to_string();
    nlohmann::json document = nlohmann::json::parse(saved);
    document["nodes"][0]["components"][0]["fields"]["aperture"] = 0.1;
    const auto parsed = runtime::scene_document::parse(document.dump());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene().root);
    REQUIRE(loaded.size() == 1);
    const runtime::camera_component* copy = loaded.front()->get_component<runtime::camera_component>();
    REQUIRE(copy != nullptr);
    CHECK(copy->get()->lens().aperture == rendering_engine::lens_settings::min_aperture);
    CHECK(copy->get()->lens().focal_length == 135.0f);

    runtime::node& flat = fixture.scene().create_node(core::string_id{"flat"});
    flat.add_component(runtime::camera_component{std::make_unique<rendering_engine::orthographic_camera>()});
    const nlohmann::json flat_fields = check_round_trip(fixture.scene(), flat)[0]["fields"];
    CHECK_FALSE(flat_fields.contains("depth_of_field"));
    CHECK_FALSE(flat_fields.contains("focus_distance"));
}

TEST_CASE("reflection: a camera of either projection saves its lens and film effects and a load holds them to their "
          "range")
{
    engine_fixture fixture;
    runtime::camera_component camera{std::make_unique<rendering_engine::orthographic_camera>()};
    rendering_engine::lens_settings lens{};
    lens.lens_flare = 1.5f;
    lens.chromatic_aberration = 0.01f;
    lens.vignette = 0.5f;
    lens.film_grain = 0.25f;
    lens.sharpen = 0.75f;
    camera.get()->set_lens(lens);
    runtime::node& eye = fixture.scene().create_node(core::string_id{"eye"});
    eye.add_component(std::move(camera));

    const nlohmann::json fields = check_round_trip(fixture.scene(), eye)[0]["fields"];
    CAPTURE(fields.dump());
    CHECK(fields["lens_flare"] == 1.5);
    CHECK(fields["chromatic_aberration"].get<double>() == doctest::Approx(0.01));
    CHECK(fields["vignette"] == 0.5);
    CHECK(fields["film_grain"] == 0.25);
    CHECK(fields["sharpen"] == 0.75);

    const std::string saved = runtime::save_subtree(eye).to_string();
    nlohmann::json document = nlohmann::json::parse(saved);
    document["nodes"][0]["components"][0]["fields"]["vignette"] = 4.0;
    document["nodes"][0]["components"][0]["fields"]["chromatic_aberration"] = 1.0;
    document["nodes"][0]["components"][0]["fields"]["lens_flare"] = -2.0;
    const auto parsed = runtime::scene_document::parse(document.dump());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene().root);
    REQUIRE(loaded.size() == 1);
    const runtime::camera_component* copy = loaded.front()->get_component<runtime::camera_component>();
    REQUIRE(copy != nullptr);
    CHECK(copy->get()->lens().vignette == 1.0f);
    CHECK(copy->get()->lens().chromatic_aberration == rendering_engine::lens_settings::max_chromatic_aberration);
    CHECK(copy->get()->lens().sharpen == 0.75f);
    CHECK(copy->get()->lens().lens_flare == 0.0f);
}

TEST_CASE("reflection: a camera made from the default settings has a 70 degree vertical field of view")
{
    engine_fixture fixture;
    REQUIRE(fixture.engine.settings->camera.field_of_view == 70.0f);

    const runtime::type_info* camera_type = runtime::default_type_registry().find("camera");
    REQUIRE(camera_type != nullptr);
    runtime::node& eye = fixture.scene().create_node(core::string_id{"eye"});
    REQUIRE(camera_type->attach(eye, nullptr));
    const runtime::camera_component* camera = eye.get_component<runtime::camera_component>();
    REQUIRE(camera != nullptr);
    const auto* perspective = dynamic_cast<const rendering_engine::perspective_camera*>(camera->get());
    REQUIRE(perspective != nullptr);

    const float half_angle = 35.0f * core::math::pi / 180.0f;
    CHECK(perspective->get_field_of_view() == doctest::Approx(2.0f * half_angle));
    // The projection's [1][1], column-major: the y scale, 1 / tan(fov / 2).
    const float y_scale = perspective->get_projection_matrix().m[1 * 4 + 1];
    CHECK(y_scale == doctest::Approx(1.0f / std::tan(half_angle)));
}

TEST_CASE("reflection: a camera made with its scene's services keeps their field of view through a clone and a load")
{
    engine_fixture fixture;
    // Not the compiled default, so a factory that missed the scene's services would show.
    fixture.engine.settings->camera.field_of_view = 40.0f;
    const float expected = 40.0f * core::math::pi / 180.0f;

    const runtime::type_info* camera_type = runtime::default_type_registry().find("camera");
    REQUIRE(camera_type != nullptr);
    runtime::node& source = fixture.scene().create_node(core::string_id{"eye"});
    REQUIRE(camera_type->attach(source, nullptr));
    auto field_of_view = [](runtime::node& target)
    {
        const runtime::camera_component* camera = target.get_component<runtime::camera_component>();
        REQUIRE(camera != nullptr);
        const auto* perspective = dynamic_cast<const rendering_engine::perspective_camera*>(camera->get());
        REQUIRE(perspective != nullptr);
        return perspective->get_field_of_view();
    };
    CHECK(field_of_view(source) == doctest::Approx(expected));

    runtime::node& copy = fixture.scene().clone(source);
    CHECK(field_of_view(copy) == doctest::Approx(expected));

    const auto parsed = runtime::scene_document::parse(runtime::save_subtree(source).to_string());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene().root);
    REQUIRE(loaded.size() == 1);
    CHECK(field_of_view(*loaded.front()) == doctest::Approx(expected));
    CHECK(saved_components(copy) == saved_components(*loaded.front()));
}
