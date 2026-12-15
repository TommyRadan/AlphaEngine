// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/input_simulation.hpp>
#include <core/subscription.hpp>

// The simulator queues the events platform::window would emit; core::input takes them at the bus's next flush, as
// the engine's input stage delivers them.

namespace
{
    struct simulation_fixture
    {
        simulation_fixture()
        {
            core::input_settings settings;
            settings.max_players = 2;
            input.init(bus, settings);
            input.bind_action("jump",
                              {core::action_binding::from_key(core::key_code::space),
                               core::action_binding::from_gamepad_button(core::gamepad_button_code::south)});
        }

        ~simulation_fixture()
        {
            input.quit();
        }

        simulation_fixture(const simulation_fixture&) = delete;
        simulation_fixture& operator=(const simulation_fixture&) = delete;

        core::event_bus bus;
        core::input input;
        core::input_simulator simulator{bus};
    };

    core::action_binding binding(const char* text)
    {
        const auto parsed = core::parse_action_binding(text);
        REQUIRE(parsed.has_value());
        return *parsed;
    }
} // namespace

TEST_CASE("input simulation: a simulated key reaches the actions at the next flush")
{
    simulation_fixture fixture;
    CHECK(fixture.simulator.set_control(binding("key:space"), true, std::nullopt));
    CHECK_FALSE(fixture.input.is_action_down("jump"));
    fixture.bus.flush();
    CHECK(fixture.input.is_action_down("jump"));
    CHECK(fixture.input.last_device().device == core::input_device::keyboard_mouse);
    fixture.simulator.set_control(binding("key:space"), false, std::nullopt);
    fixture.bus.flush();
    CHECK_FALSE(fixture.input.is_action_down("jump"));
}

TEST_CASE("input simulation: a virtual gamepad drives the first player and its prompts, and goes when disconnected")
{
    simulation_fixture fixture;
    core::input_simulator& simulator = fixture.simulator;
    // No pad connected: a gamepad control queues nothing.
    CHECK_FALSE(simulator.set_control(binding("gamepad_button:south"), true, std::nullopt));
    CHECK_FALSE(simulator.set_control(binding("gamepad_button:south"), true, 5u));

    const std::uint32_t pad = simulator.connect_gamepad(core::gamepad_family::playstation);
    CHECK(pad >= core::input_simulator::first_virtual_gamepad);
    CHECK(simulator.is_connected(pad));
    CHECK(simulator.set_control(binding("gamepad_button:south"), true, pad));
    fixture.bus.flush();
    CHECK(fixture.input.player_gamepad(0) == pad);
    CHECK(fixture.input.is_action_down("jump"));
    CHECK(fixture.input.last_device() ==
          core::last_input_device{core::input_device::gamepad, core::gamepad_family::playstation});
    CHECK(fixture.input.prompt(0, "jump") == "playstation_south");

    // An axis binding moves the axis to its side; a stick is clamped to its range.
    fixture.input.bind_action(
        "left", {core::action_binding::from_gamepad_axis(core::gamepad_axis_code::left_x, core::axis_sign::negative)});
    CHECK(simulator.set_control(binding("gamepad_axis:left_x-"), true, pad));
    fixture.bus.flush();
    CHECK(fixture.input.is_action_down("left"));
    CHECK(simulator.set_axis(pad, core::gamepad_axis_code::left_x, 3.0f));
    fixture.bus.flush();
    CHECK_FALSE(fixture.input.is_action_down("left"));
    CHECK_FALSE(simulator.set_axis(pad, core::gamepad_axis_code::unknown, 1.0f));

    CHECK(simulator.disconnect_gamepad(pad));
    CHECK_FALSE(simulator.disconnect_gamepad(pad));
    fixture.bus.flush();
    CHECK_FALSE(fixture.input.player_gamepad(0).has_value());
    CHECK_FALSE(fixture.input.is_action_down("jump"));

    // A second pad takes the next id; release_all lets every one go.
    const std::uint32_t second = simulator.connect_gamepad(core::gamepad_family::xbox);
    CHECK(second == pad + 1);
    simulator.release_all();
    CHECK_FALSE(simulator.is_connected(second));
}

TEST_CASE("input simulation: a simulated press completes a rebind listen")
{
    simulation_fixture fixture;
    const std::uint32_t pad = fixture.simulator.connect_gamepad(core::gamepad_family::xbox);
    fixture.bus.flush();
    fixture.input.listen_for_next_input(0, "jump", false);
    CHECK(fixture.input.is_listening());
    fixture.simulator.set_control(binding("gamepad_button:east"), true, pad);
    fixture.simulator.set_control(binding("gamepad_button:east"), false, pad);
    fixture.bus.flush();
    CHECK_FALSE(fixture.input.is_listening());
    CHECK(fixture.input.prompt(0, "jump") == "xbox_east");
}

TEST_CASE("input simulation: the mouse's events carry the place it was moved to, and typed text arrives whole")
{
    simulation_fixture fixture;
    std::vector<std::string> heard;
    const core::subscription moves = fixture.bus.subscribe<core::mouse_move>(
        [&](const core::mouse_move& event)
        { heard.push_back("move " + std::to_string(int(event.m_x)) + " " + std::to_string(int(event.m_delta_x))); });
    const core::subscription downs = fixture.bus.subscribe<core::mouse_key_down>(
        [&](const core::mouse_key_down& event)
        { heard.push_back("down " + std::to_string(int(event.m_x)) + " " + std::to_string(int(event.m_y))); });
    const core::subscription wheels = fixture.bus.subscribe<core::mouse_wheel>(
        [&](const core::mouse_wheel& event) { heard.push_back("wheel " + std::to_string(int(event.m_delta_y))); });
    const core::subscription texts = fixture.bus.subscribe<core::text_input>(
        [&](const core::text_input& event) { heard.push_back("text " + event.m_text); });

    fixture.simulator.move_mouse({100.0f, 40.0f});
    fixture.simulator.move_mouse({130.0f, 50.0f});
    fixture.simulator.set_control(binding("mouse_button:left"), true, std::nullopt);
    fixture.simulator.turn_wheel({0.0f, -2.0f});
    fixture.simulator.type_text("Ada");
    CHECK(heard.empty());
    fixture.bus.flush();
    const std::vector<std::string> expected{"move 100 100", "move 130 30", "down 130 50", "wheel -2", "text Ada"};
    CHECK(heard == expected);
    CHECK(fixture.simulator.mouse_position() == core::math::vec2{130.0f, 50.0f});
    CHECK(fixture.input.mouse_position() == core::math::vec2{130.0f, 50.0f});
}

TEST_CASE("input simulation: a family's name reads back as the family")
{
    CHECK(core::parse_gamepad_family("playstation") == core::gamepad_family::playstation);
    CHECK(core::parse_gamepad_family("gamepad") == core::gamepad_family::unknown);
    CHECK_FALSE(core::parse_gamepad_family("joystick").has_value());
    for (const core::gamepad_family family :
         {core::gamepad_family::xbox, core::gamepad_family::playstation, core::gamepad_family::nintendo})
    {
        CHECK(core::parse_gamepad_family(core::gamepad_family_name(family)) == family);
    }
}

TEST_CASE("input simulation: what an owner holds is let go of when it is released, and no one else's")
{
    simulation_fixture fixture;
    core::input_simulator& simulator = fixture.simulator;
    fixture.input.bind_action("left", {core::action_binding::from_key(core::key_code::a)});
    fixture.input.bind_action(
        "aim",
        {core::action_binding::from_gamepad_axis(core::gamepad_axis_code::left_trigger, core::axis_sign::positive)});

    simulator.set_owner(1);
    const std::uint32_t pad = simulator.connect_gamepad(core::gamepad_family::xbox);
    simulator.set_control(binding("gamepad_button:south"), true, pad);
    simulator.set_axis(pad, core::gamepad_axis_code::left_trigger, 1.0f);
    simulator.set_control(binding("key:space"), true, std::nullopt);
    simulator.set_owner(2);
    simulator.set_control(binding("key:a"), true, std::nullopt);
    fixture.bus.flush();
    CHECK(fixture.input.is_action_down("jump"));
    CHECK(fixture.input.is_action_down("aim"));
    CHECK(fixture.input.is_action_down("left"));
    CHECK(simulator.held_count() == 4);

    // Owner 1 goes mid-press: its key, button and axis are let go of and its pad leaves player 0.
    simulator.release(1);
    fixture.bus.flush();
    CHECK_FALSE(fixture.input.is_action_down("jump"));
    CHECK_FALSE(fixture.input.is_action_down("aim"));
    CHECK_FALSE(simulator.is_connected(pad));
    CHECK_FALSE(fixture.input.player_gamepad(0).has_value());
    CHECK(fixture.input.is_action_down("left"));
    CHECK(simulator.held_count() == 1);

    // A control let go of is no longer held; release_all lets go of the rest.
    simulator.set_control(binding("key:a"), false, std::nullopt);
    CHECK(simulator.held_count() == 0);
    simulator.set_control(binding("key:a"), true, std::nullopt);
    simulator.release_all();
    fixture.bus.flush();
    CHECK_FALSE(fixture.input.is_action_down("left"));
}

TEST_CASE("input simulation: a value that is not finite queues nothing")
{
    simulation_fixture fixture;
    core::input_simulator& simulator = fixture.simulator;
    const std::uint32_t pad = simulator.connect_gamepad(core::gamepad_family::xbox);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    CHECK_FALSE(simulator.set_axis(pad, core::gamepad_axis_code::left_x, nan));
    CHECK_FALSE(simulator.move_mouse({nan, 10.0f}));
    CHECK_FALSE(simulator.turn_wheel({0.0f, infinity}));
    CHECK(simulator.mouse_position() == core::math::vec2{0.0f, 0.0f});
    CHECK(simulator.held_count() == 0);
}
