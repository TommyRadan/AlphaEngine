// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/vehicle_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_vehicle.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/runtime/physics_fixture.hpp>

// The vehicles, like the bodies, are registered through the world's attach calls with the heap state a
// vehicle_component would own, so the world runs without the engine.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    // The car's body: a box of these half extents and this mass, its node's origin at the box's centre.
    constexpr math::vec3 k_body_half_extents{2.0f, 0.9f, 0.3f};
    constexpr float k_body_mass = 1500.0f;

    // The default car with its wheels drawn by children of its node.
    physics::vehicle_settings drawn_car()
    {
        physics::vehicle_settings settings;
        settings.axles[0].left_wheel = "front_left";
        settings.axles[0].right_wheel = "front_right";
        settings.axles[1].left_wheel = "rear_left";
        settings.axles[1].right_wheel = "rear_right";
        return settings;
    }

    struct vehicle_fixture : tests::physics_fixture
    {
        vehicle_fixture()
        {
            // A level floor, larger than the physics fixture's, whose top is at z = 0.
            floor = add_box(math::vec3{0.0f, 0.0f, -0.5f}, math::vec3{200.0f, 200.0f, 0.5f}).owner;
        }

        // The vehicles' state goes before the world the base quits, so it leaves the world first.
        ~vehicle_fixture()
        {
            for (physics::vehicle_state& state : vehicles)
            {
                if (state.attached != nullptr)
                {
                    world.detach(state);
                }
            }
        }

        vehicle_fixture(const vehicle_fixture&) = delete;
        vehicle_fixture& operator=(const vehicle_fixture&) = delete;
        vehicle_fixture(vehicle_fixture&&) = delete;
        vehicle_fixture& operator=(vehicle_fixture&&) = delete;

        // A car at @p position, its body's centre there, with @p settings; its wheels' nodes are its children.
        runtime::node& add_car(const math::vec3& position, const physics::vehicle_settings& settings = drawn_car())
        {
            physics::collider_settings shape;
            shape.half_extents = k_body_half_extents;
            physics::rigidbody_state& body = add_body(position, shape, k_body_mass);
            runtime::node& car = *body.owner;
            for (const char* name : {"front_left", "front_right", "rear_left", "rear_right"})
            {
                scene.create_node(core::string_id{name}, &car);
            }
            physics::vehicle_state& state = vehicles.emplace_back();
            state.settings = settings;
            world.attach(car, state);
            return car;
        }

        physics::vehicle_state& vehicle(std::size_t index = 0)
        {
            return vehicles[index];
        }

        runtime::node* floor{nullptr};
        // The vehicle state the world points at; a deque keeps its addresses stable while it grows.
        std::deque<physics::vehicle_state> vehicles;
    };

    math::vec3 forward_of(const runtime::node& car)
    {
        return car.transform.get_quaternion() * math::world_forward;
    }

    math::vec3 up_of(const runtime::node& car)
    {
        return car.transform.get_quaternion() * math::world_up;
    }

    // The car's heading in degrees about +Z: 0 along +X, positive to the left.
    float heading_of(const runtime::node& car)
    {
        const math::vec3 forward = forward_of(car);
        return std::atan2(forward.y, forward.x) * 180.0f / 3.14159265f;
    }

    std::size_t wheels_in_contact(const physics::vehicle_state& state)
    {
        return static_cast<std::size_t>(std::count_if(
            state.wheels.begin(), state.wheels.end(), [](const physics::vehicle_wheel_state& w) { return w.contact; }));
    }

    runtime::node* child(runtime::node& parent, const char* name)
    {
        for (runtime::node* candidate : parent.children())
        {
            if (candidate->name() == core::string_id{name})
            {
                return candidate;
            }
        }
        return nullptr;
    }
} // namespace

TEST_CASE("vehicles: the default car steers at the front and drives at the back")
{
    const runtime::vehicle_component car;
    const physics::vehicle_settings& settings = car.settings();
    REQUIRE(settings.axles.size() == 2);
    CHECK(car.wheel_count() == 4);
    CHECK(settings.axles[0].max_steer_angle > 0.0f);
    CHECK_FALSE(settings.axles[0].driven);
    CHECK(settings.axles[1].max_steer_angle == 0.0f);
    CHECK(settings.axles[1].driven);
    CHECK(settings.axles[1].max_handbrake_torque > 0.0f);
    CHECK(settings.axles[0].position.x > settings.axles[1].position.x);
    CHECK(settings.transmission == physics::transmission_mode::automatic);
    CHECK_FALSE(settings.gear_ratios.empty());
    CHECK_FALSE(car.is_simulated());
    CHECK(car.forward_speed() == 0.0f);
    CHECK(car.wheels_in_contact() == 0);
    // A wheel past the last, or of a vehicle not yet made, reads as a wheel in the air.
    CHECK_FALSE(car.wheel(10).contact);
}

TEST_CASE("vehicles: a vehicle component keeps its input until it is changed")
{
    runtime::vehicle_component car;
    car.set_input(0.5f, -0.25f, 0.0f, 1.0f);
    CHECK(car.input().throttle == 0.5f);
    CHECK(car.input().steering == -0.25f);
    CHECK(car.input().brake == 0.0f);
    CHECK(car.input().handbrake == 1.0f);

    car.set_throttle(-1.0f);
    car.set_steering(1.0f);
    car.set_brake(0.75f);
    car.set_handbrake(0.0f);
    car.set_gear(3);
    const physics::vehicle_input expected{-1.0f, 1.0f, 0.75f, 0.0f, 3};
    CHECK(car.input() == expected);

    // Moving the component moves its settings and input with it.
    physics::vehicle_settings truck;
    truck.axles.push_back(physics::default_rear_axle());
    car.set_settings(truck);
    runtime::vehicle_component moved{std::move(car)};
    CHECK(moved.wheel_count() == 6);
    CHECK(moved.input() == expected);
}

TEST_CASE("vehicles: a vehicle saves its axles and gears by count and entry, and loads and clones them back")
{
    tests::physics_fixture fixture;
    physics::vehicle_settings settings = drawn_car();
    physics::vehicle_axle middle = physics::default_rear_axle();
    middle.position = math::vec3{-0.2f, 0.85f, -0.05f};
    middle.wheel_radius = 0.45f;
    middle.wheel_width = 0.3f;
    middle.suspension_min_length = 0.05f;
    middle.suspension_max_length = 0.5f;
    middle.suspension_frequency = 2.0f;
    middle.suspension_damping = 0.7f;
    middle.max_brake_torque = 2500.0f;
    middle.anti_roll_bar = 0.0f;
    middle.left_wheel = "middle_left";
    settings.axles.insert(settings.axles.begin() + 1, middle);
    settings.axles[0].max_steer_angle = 35.0f;
    settings.max_engine_torque = 900.0f;
    settings.min_rpm = 800.0f;
    settings.max_rpm = 5000.0f;
    settings.transmission = physics::transmission_mode::manual;
    settings.gear_ratios = {3.5f, 2.0f, 1.2f, 0.8f, 0.6f, 0.5f};
    settings.reverse_gear_ratio = 3.8f;
    settings.shift_up_rpm = 3500.0f;
    settings.shift_down_rpm = 1500.0f;
    settings.shift_time = 0.25f;
    settings.clutch_release_time = 0.2f;
    settings.clutch_strength = 8.0f;
    settings.differential_ratio = 4.1f;
    settings.limited_slip_ratio = 1.6f;
    settings.max_pitch_roll_angle = 60.0f;
    settings.cast = physics::wheel_cast::sphere;

    runtime::node& source = fixture.scene.create_node(core::string_id{"truck"});
    source.add_component(runtime::vehicle_component{settings});

    const runtime::prefab_document saved = runtime::save_subtree(source);
    const nlohmann::json document = nlohmann::json::parse(saved.to_string());
    const nlohmann::json& components = document["nodes"][0]["components"];
    REQUIRE(components.size() == 1);
    const nlohmann::json& entry = components[0];
    CAPTURE(entry.dump());
    CHECK(entry["type"] == "vehicle");
    const nlohmann::json& fields = entry["fields"];
    CHECK(fields["axle_count"] == 3);
    CHECK(fields["gear_count"] == 6);
    CHECK(fields["transmission"] == "manual");
    CHECK(fields["wheel_cast"] == "sphere");
    CHECK(fields["gear_6"].get<float>() == doctest::Approx(0.5f));
    CHECK(fields["axle_2"]["type"] == "vehicle_axle");
    CHECK(fields["axle_2"]["fields"]["wheel_radius"].get<float>() == doctest::Approx(0.45f));
    CHECK(fields["axle_2"]["fields"]["left_wheel"] == "middle_left");
    CHECK_FALSE(fields.contains("axle_4"));
    CHECK_FALSE(fields.contains("throttle"));

    const std::optional<runtime::scene_document> parsed = runtime::scene_document::parse(saved.to_string());
    REQUIRE(parsed.has_value());
    const std::vector<runtime::node*> loaded = runtime::instantiate(*parsed, fixture.scene.root);
    REQUIRE(loaded.size() == 1);
    const auto* loaded_vehicle = loaded.front()->get_component<runtime::vehicle_component>();
    REQUIRE(loaded_vehicle != nullptr);
    CHECK(loaded_vehicle->settings() == settings);

    runtime::node& copy = fixture.scene.clone(source);
    const auto* copied_vehicle = copy.get_component<runtime::vehicle_component>();
    REQUIRE(copied_vehicle != nullptr);
    CHECK(copied_vehicle->settings() == settings);

    // Fewer axles and gears than the default load as fewer.
    physics::vehicle_settings trike;
    trike.axles = {physics::default_rear_axle()};
    trike.gear_ratios = {1.5f};
    runtime::node& small = fixture.scene.create_node(core::string_id{"trike"});
    small.add_component(runtime::vehicle_component{trike});
    const auto reparsed = runtime::scene_document::parse(runtime::save_subtree(small).to_string());
    REQUIRE(reparsed.has_value());
    const std::vector<runtime::node*> reloaded = runtime::instantiate(*reparsed, fixture.scene.root);
    REQUIRE(reloaded.size() == 1);
    CHECK(reloaded.front()->get_component<runtime::vehicle_component>()->settings() == trike);
}

TEST_CASE("vehicles: the type registry refuses an axle or gear count out of range")
{
    const runtime::type_info* type = runtime::default_type_registry().find("vehicle");
    REQUIRE(type != nullptr);
    runtime::vehicle_component car;
    const auto field = [&](const char* name) -> const runtime::field_info&
    {
        const auto found = std::find_if(
            type->fields.begin(), type->fields.end(), [&](const runtime::field_info& f) { return f.name == name; });
        REQUIRE(found != type->fields.end());
        return *found;
    };
    CHECK_FALSE(field("axle_count").set(&car, runtime::field_value{std::int64_t{-1}}, nullptr));
    CHECK_FALSE(field("axle_count").set(&car, runtime::field_value{std::int64_t{17}}, nullptr));
    CHECK_FALSE(field("gear_count").set(&car, runtime::field_value{std::int64_t{0}}, nullptr));
    CHECK(car.settings().axles.size() == 2);

    // A count added to repeats the last gear's ratio and adds default axles.
    CHECK(field("gear_count").set(&car, runtime::field_value{std::int64_t{7}}, nullptr));
    CHECK(car.settings().gear_ratios.size() == 7);
    CHECK(car.settings().gear_ratios.back() == car.settings().gear_ratios[4]);
    CHECK(field("axle_count").set(&car, runtime::field_value{std::int64_t{3}}, nullptr));
    CHECK(car.settings().axles.back() == physics::vehicle_axle{});
    // An entry past the count, or of another object type, is refused.
    const std::vector<runtime::field_info> extra = type->extra_fields(&car);
    CHECK(extra.size() == 10);
    const runtime::object_value wrong{"not_an_axle", {}};
    for (const runtime::field_info& entry : extra)
    {
        if (entry.name == "axle_1")
        {
            CHECK_FALSE(entry.set(&car, runtime::field_value{wrong}, nullptr));
        }
    }
}

TEST_CASE("vehicles: a car settles on its four wheels and poses their nodes")
{
    vehicle_fixture fixture;
    runtime::node& car = fixture.add_car(math::vec3{0.0f, 0.0f, 0.9f});
    // Made at the first step.
    CHECK(fixture.world.vehicle_count() == 0);
    fixture.step(2.0);
    CHECK(fixture.world.vehicle_count() == 1);

    const physics::vehicle_state& state = fixture.vehicle();
    REQUIRE(state.simulated);
    REQUIRE(state.wheels.size() == 4);
    CHECK(wheels_in_contact(state) == 4);
    for (const physics::vehicle_wheel_state& wheel : state.wheels)
    {
        CHECK(wheel.contact_node.get() == fixture.floor);
        CHECK(wheel.contact_point.z == doctest::Approx(0.0f).epsilon(0.02));
        CHECK(wheel.suspension_length > 0.1f);
        CHECK(wheel.suspension_length < 0.35f);
    }
    // At rest on its springs: the body clear of the floor, level and standing still.
    const math::vec3 position = car.transform.get_position();
    CHECK(position.z > 0.4f);
    CHECK(position.z < 0.8f);
    CHECK(math::dot(up_of(car), math::world_up) > 0.999f);
    CHECK(std::abs(state.forward_speed) < 0.05f);
    CHECK(state.gear >= 0);

    // Each wheel's node hangs below its axle by the suspension's length, the right ones mirrored.
    const runtime::node* front_left = child(car, "front_left");
    const runtime::node* rear_right = child(car, "rear_right");
    REQUIRE(front_left != nullptr);
    REQUIRE(rear_right != nullptr);
    const math::vec3 left = front_left->transform.get_position();
    CHECK(left.x == doctest::Approx(1.3f));
    CHECK(left.y == doctest::Approx(0.8f));
    CHECK(left.z == doctest::Approx(-state.wheels[0].suspension_length).epsilon(0.01));
    const math::vec3 right = rear_right->transform.get_position();
    CHECK(right.x == doctest::Approx(-1.3f));
    CHECK(right.y == doctest::Approx(-0.8f));

    // The debug wireframe draws the wheels, green while they touch the ground.
    std::vector<math::vec3> positions;
    std::vector<math::vec3> colors;
    fixture.world.debug_lines(positions, colors);
    CHECK(std::count(colors.begin(), colors.end(), math::vec3{0.3f, 1.0f, 0.4f}) > 0);
}

TEST_CASE("vehicles: a car accelerates, steers through a turn and brakes to a stop on a flat floor")
{
    vehicle_fixture fixture;
    runtime::node& car = fixture.add_car(math::vec3{-60.0f, 0.0f, 0.9f});
    physics::vehicle_state& state = fixture.vehicle();
    fixture.step(1.0);
    REQUIRE(state.simulated);

    // Full throttle, straight ahead.
    state.input.throttle = 1.0f;
    fixture.step(3.0);
    CHECK(state.forward_speed > 8.0f);
    CHECK(state.gear >= 1);
    CHECK(state.engine_rpm > state.settings.min_rpm);
    CHECK(car.transform.get_position().x > -50.0f);
    CHECK(std::abs(car.transform.get_position().y) < 0.5f);
    CHECK(std::abs(heading_of(car)) < 3.0f);
    CHECK(math::dot(up_of(car), math::world_up) > 0.98f);
    CHECK(wheels_in_contact(state) == 4);

    // Steering right at part throttle turns the car to the right (towards -Y).
    state.input.throttle = 0.3f;
    state.input.steering = 1.0f;
    fixture.step(0.25);
    CHECK(state.wheels[0].steer_angle < -10.0f);
    CHECK(state.wheels[2].steer_angle == 0.0f);
    fixture.step(1.25);
    CHECK(heading_of(car) < -20.0f);
    CHECK(math::dot(up_of(car), math::world_up) > 0.95f);
    CHECK(wheels_in_contact(state) >= 3);

    // Straight again, the brakes bring it to a stop.
    state.input.throttle = 0.0f;
    state.input.steering = 0.0f;
    state.input.brake = 1.0f;
    fixture.step(4.0);
    CHECK(std::abs(state.forward_speed) < 0.2f);
    CHECK(math::dot(up_of(car), math::world_up) > 0.99f);
    CHECK(wheels_in_contact(state) == 4);
    const auto stopped_at = static_cast<float>(car.transform.get_position().x);
    fixture.step(1.0);
    CHECK(car.transform.get_position().x == doctest::Approx(stopped_at).epsilon(0.001));
}

TEST_CASE("vehicles: the automatic gearbox reverses on a negative throttle, the manual one keeps its gear")
{
    vehicle_fixture fixture;
    runtime::node& backwards = fixture.add_car(math::vec3{-60.0f, -20.0f, 0.9f});
    physics::vehicle_settings manual = drawn_car();
    manual.transmission = physics::transmission_mode::manual;
    fixture.add_car(math::vec3{-60.0f, 20.0f, 0.9f}, manual);
    fixture.step(1.0);

    physics::vehicle_state& automatic = fixture.vehicle(0);
    physics::vehicle_state& held = fixture.vehicle(1);
    automatic.input.throttle = -1.0f;
    held.input.throttle = 1.0f;
    held.input.gear = 2;
    fixture.step(3.0);
    CHECK(automatic.gear == -1);
    CHECK(automatic.forward_speed < -2.0f);
    CHECK(backwards.transform.get_position().x < -61.0f);
    CHECK(held.gear == 2);
    CHECK(held.forward_speed > 2.0f);

    // Neutral leaves it rolling on, and a negative throttle in a forward gear does nothing.
    held.input.gear = 0;
    held.input.throttle = -1.0f;
    fixture.step(0.5);
    CHECK(held.gear == 0);
    CHECK(held.forward_speed > 1.0f);
}

TEST_CASE("vehicles: a vehicle waits for a dynamic body, leaves while disabled and is made again on a change")
{
    vehicle_fixture fixture;

    // A node with no body carries no vehicle.
    runtime::node& bare = fixture.scene.create_node(core::string_id{"bare"});
    physics::vehicle_state& waiting = fixture.vehicles.emplace_back();
    fixture.world.attach(bare, waiting);
    fixture.step(0.25);
    CHECK_FALSE(waiting.simulated);

    runtime::node& car = fixture.add_car(math::vec3{0.0f, 0.0f, 0.9f});
    physics::vehicle_state& state = fixture.vehicle(1);
    fixture.step(0.25);
    CHECK(state.simulated);
    CHECK(fixture.world.vehicle_count() == 1);

    state.active = false;
    fixture.world.refresh_active(state);
    fixture.step(0.25);
    CHECK_FALSE(state.simulated);
    state.active = true;
    fixture.world.refresh_active(state);
    fixture.step(0.25);
    CHECK(state.simulated);

    // A third axle makes it again with six wheels.
    state.settings.axles.push_back(physics::default_rear_axle());
    fixture.step(0.25);
    CHECK(state.simulated);
    CHECK(state.wheels.size() == 6);

    // No axles: no vehicle.
    state.settings.axles.clear();
    fixture.step(0.25);
    CHECK_FALSE(state.simulated);

    fixture.world.detach(state);
    fixture.world.detach(waiting);
    fixture.step(0.25);
    CHECK(state.attached == nullptr);
    CHECK(fixture.world.vehicle_count() == 0);
    CHECK(car.transform.get_position().z > 0.0f);
}
