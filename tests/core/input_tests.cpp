// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/subscription.hpp>
#include <tests/support/test_support.hpp>

// core::input reads nothing from the OS: it follows the raw input events platform::window emits on the bus, so
// each test drives it by emitting those events itself.

namespace
{
    // An input subsystem wired to its own event bus, quit again when the test is done.
    struct input_fixture
    {
        explicit input_fixture(unsigned int players = 4, core::input_settings settings = {})
        {
            settings.max_players = players;
            input.init(bus, settings);
        }

        ~input_fixture()
        {
            input.quit();
        }

        input_fixture(const input_fixture&) = delete;
        input_fixture& operator=(const input_fixture&) = delete;

        void press(core::key_code key)
        {
            bus.emit<core::key_down>(key);
        }

        void repeat(core::key_code key)
        {
            bus.emit<core::key_down>(key, key, true);
        }

        void release(core::key_code key)
        {
            bus.emit<core::key_up>(key);
        }

        void connect(std::uint32_t id, std::string device_key = {})
        {
            bus.emit<core::gamepad_connected>(id, std::move(device_key));
        }

        void disconnect(std::uint32_t id)
        {
            bus.emit<core::gamepad_disconnected>(id);
        }

        void button(std::uint32_t id, core::gamepad_button_code code, bool pressed)
        {
            bus.emit<core::gamepad_button>(id, code, pressed);
        }

        void axis(std::uint32_t id, core::gamepad_axis_code code, float value)
        {
            bus.emit<core::gamepad_axis>(id, code, value);
        }

        core::event_bus bus;
        core::input input;
    };

    struct assignment
    {
        std::uint32_t id;
        int previous;
        int player;

        bool operator==(const assignment&) const = default;
    };
} // namespace

TEST_CASE("input: a bound key drives the action's held state live and its edges per fixed step")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});

    CHECK_FALSE(input.is_action_down("jump"));

    fixture.press(core::key_code::space);
    // Held is live; the edge waits for the next fixed step to latch it.
    CHECK(input.is_action_down("jump"));
    CHECK_FALSE(input.was_action_pressed("jump"));

    input.begin_step();
    CHECK(input.was_action_pressed("jump"));
    CHECK_FALSE(input.was_action_released("jump"));

    // The edge answers for one step only.
    input.begin_step();
    CHECK_FALSE(input.was_action_pressed("jump"));
    CHECK(input.is_action_down("jump"));

    fixture.release(core::key_code::space);
    CHECK_FALSE(input.is_action_down("jump"));
    input.begin_step();
    CHECK(input.was_action_released("jump"));
    CHECK_FALSE(input.was_action_pressed("jump"));
    input.begin_step();
    CHECK_FALSE(input.was_action_released("jump"));
}

TEST_CASE("input: a held key reports one press however often the OS repeats it")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});

    fixture.press(core::key_code::space);
    input.begin_step();
    REQUIRE(input.was_action_pressed("jump"));

    // OS repeats, and a second down with no up in between, are no new press.
    fixture.repeat(core::key_code::space);
    fixture.repeat(core::key_code::space);
    fixture.press(core::key_code::space);
    input.begin_step();
    CHECK_FALSE(input.was_action_pressed("jump"));
    CHECK(input.is_action_down("jump"));

    fixture.release(core::key_code::space);
    input.begin_step();
    CHECK(input.was_action_released("jump"));
}

TEST_CASE("input: a release of a key never seen pressed reports no edge")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});

    // What platform::window sends when the key went down while the keyboard was captured.
    fixture.release(core::key_code::space);
    input.begin_step();
    CHECK_FALSE(input.was_action_released("jump"));
    CHECK_FALSE(input.is_action_down("jump"));
}

TEST_CASE("input: mouse buttons and gamepad buttons report an edge only on a change of state")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("fire",
                      {core::action_binding::from_mouse_button(core::mouse_key_code::left),
                       core::action_binding::from_gamepad_button(core::gamepad_button_code::south)});
    fixture.connect(1);

    fixture.bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 0.0f, 0.0f);
    input.begin_step();
    REQUIRE(input.was_action_pressed("fire"));
    fixture.bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 0.0f, 0.0f);
    fixture.button(1, core::gamepad_button_code::south, false);
    input.begin_step();
    CHECK_FALSE(input.was_action_pressed("fire"));
    CHECK_FALSE(input.was_action_released("fire"));

    fixture.bus.emit<core::mouse_key_up>(core::mouse_key_code::left, 0.0f, 0.0f);
    fixture.bus.emit<core::mouse_key_up>(core::mouse_key_code::left, 0.0f, 0.0f);
    input.begin_step();
    CHECK(input.was_action_released("fire"));
    input.begin_step();
    CHECK_FALSE(input.was_action_released("fire"));

    fixture.button(1, core::gamepad_button_code::south, true);
    fixture.button(1, core::gamepad_button_code::south, true);
    input.begin_step();
    CHECK(input.was_action_pressed("fire"));
}

TEST_CASE("input: a tap within one step reports both edges for that step")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("fire", {core::action_binding::from_key(core::key_code::f)});

    fixture.press(core::key_code::f);
    fixture.release(core::key_code::f);
    CHECK_FALSE(input.is_action_down("fire"));
    input.begin_step();
    CHECK(input.was_action_pressed("fire"));
    CHECK(input.was_action_released("fire"));
}

TEST_CASE("input: an action is down while any of its bindings is, and unrelated keys do nothing")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action(
        "jump",
        {core::action_binding::from_key(core::key_code::space), core::action_binding::from_key(core::key_code::w)});

    fixture.press(core::key_code::q);
    input.begin_step();
    CHECK_FALSE(input.is_action_down("jump"));
    CHECK_FALSE(input.was_action_pressed("jump"));

    fixture.press(core::key_code::w);
    fixture.press(core::key_code::space);
    fixture.release(core::key_code::w);
    CHECK(input.is_action_down("jump"));
    fixture.release(core::key_code::space);
    CHECK_FALSE(input.is_action_down("jump"));

    // A name nothing was bound to, and an out-of-range player, read as inactive.
    CHECK_FALSE(input.is_action_down("unbound"));
    CHECK_FALSE(input.is_action_down(17, "jump"));
    CHECK(input.get_axis(-1, "jump") == 0.0f);
}

TEST_CASE("input: a key-pair axis reads -1, 0 or +1 and a gamepad axis applies its dead zone")
{
    input_fixture fixture{1};
    core::input& input = fixture.input;
    input.bind_axis("move_x",
                    {core::axis_binding::from_gamepad_axis(core::gamepad_axis_code::left_x, 0.2f),
                     core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});

    CHECK(input.get_axis("move_x") == 0.0f);
    fixture.press(core::key_code::d);
    CHECK(input.get_axis("move_x") == 1.0f);
    fixture.press(core::key_code::a);
    CHECK(input.get_axis("move_x") == 0.0f);
    fixture.release(core::key_code::d);
    CHECK(input.get_axis("move_x") == -1.0f);
    fixture.release(core::key_code::a);

    fixture.connect(5);
    fixture.axis(5, core::gamepad_axis_code::left_x, 0.1f);
    CHECK(input.get_axis("move_x") == 0.0f);
    // Outside the dead zone the rest of the range is rescaled to [0, 1]: 0.6 is halfway from 0.2 to 1.
    fixture.axis(5, core::gamepad_axis_code::left_x, -0.6f);
    CHECK(input.get_axis("move_x") == doctest::Approx(-0.5f));
    fixture.axis(5, core::gamepad_axis_code::left_x, 1.0f);
    CHECK(input.get_axis("move_x") == doctest::Approx(1.0f));
}

TEST_CASE("input: binding strings parse into the bindings they name, case-insensitively")
{
    const std::optional<core::action_binding> key = core::parse_action_binding("Key:W");
    REQUIRE(key.has_value());
    CHECK(key->source == core::action_source::key);
    CHECK(key->key_value == core::key_code::w);

    const std::optional<core::action_binding> stick = core::parse_action_binding("gamepad_axis:left_y-");
    REQUIRE(stick.has_value());
    CHECK(stick->source == core::action_source::gamepad_axis);
    CHECK(stick->gamepad_axis_value == core::gamepad_axis_code::left_y);
    CHECK(stick->sign == core::axis_sign::negative);

    const std::optional<core::axis_binding> pair = core::parse_axis_binding("key_pair:a,d");
    REQUIRE(pair.has_value());
    CHECK(pair->source == core::axis_source::key_pair);
    CHECK(pair->negative_key == core::key_code::a);
    CHECK(pair->positive_key == core::key_code::d);

    // An action string is not an axis, nor the other way round, and nonsense is neither.
    CHECK_FALSE(core::parse_axis_binding("key:w").has_value());
    CHECK_FALSE(core::parse_action_binding("key_pair:a,d").has_value());
    CHECK_FALSE(core::parse_action_binding("key:no_such_key").has_value());
    CHECK_FALSE(core::parse_action_binding("w").has_value());
}

TEST_CASE("input: an action bound from a list of bindings works as one bound from a braced list")
{
    input_fixture fixture{1};
    core::input& input = fixture.input;
    const std::vector<core::action_binding> bindings{*core::parse_action_binding("key:w"),
                                                     *core::parse_action_binding("key:up")};
    input.bind_action("forward", std::span<const core::action_binding>{bindings});
    const std::vector<core::axis_binding> axes{*core::parse_axis_binding("key_pair:a,d")};
    input.bind_axis("strafe", std::span<const core::axis_binding>{axes});

    CHECK_FALSE(input.is_action_down("forward"));
    fixture.press(core::key_code::up);
    CHECK(input.is_action_down("forward"));
    fixture.release(core::key_code::up);
    fixture.press(core::key_code::d);
    CHECK(input.get_axis("strafe") == 1.0f);
}

TEST_CASE("input: connected gamepads go to the lowest free player, and a reconnect to the player it had")
{
    input_fixture fixture{2};
    core::input& input = fixture.input;
    std::vector<assignment> changes;
    const core::subscription watch = fixture.bus.subscribe<core::gamepad_assignment_changed>(
        [&](const core::gamepad_assignment_changed& e)
        { changes.push_back(assignment{e.m_id, e.m_previous_player, e.m_player}); });

    CHECK(input.max_players() == 2);
    fixture.connect(10);
    fixture.connect(11);
    CHECK(input.gamepad_player(10) == 0);
    CHECK(input.gamepad_player(11) == 1);
    CHECK(input.player_gamepad(0) == std::optional<std::uint32_t>{10});
    CHECK(input.player_gamepad(1) == std::optional<std::uint32_t>{11});

    // Every player already has one: the third drives nobody.
    fixture.connect(12);
    CHECK(input.gamepad_player(12) == core::input::k_no_player);

    CHECK(changes == std::vector<assignment>{{10, -1, 0}, {11, -1, 1}});

    // A disconnect frees the player.
    changes.clear();
    fixture.disconnect(11);
    CHECK(input.gamepad_player(11) == core::input::k_no_player);
    CHECK_FALSE(input.player_gamepad(1).has_value());
    CHECK(changes == std::vector<assignment>{{11, 1, -1}});
}

TEST_CASE("input: a reconnected gamepad returns to its player by device key, under a new instance id")
{
    input_fixture fixture{3};
    core::input& input = fixture.input;

    fixture.connect(1, "pad-a");
    fixture.connect(2, "pad-b");
    fixture.connect(3, "pad-c");
    REQUIRE(input.gamepad_player(2) == 1);

    // Both of the first two players lose their pads; pad b comes back first, under a new id, and goes to
    // player 1 although player 0 is free and lower.
    fixture.disconnect(1);
    fixture.disconnect(2);
    fixture.connect(20, "pad-b");
    CHECK(input.gamepad_player(20) == 1);
    fixture.connect(10, "pad-a");
    CHECK(input.gamepad_player(10) == 0);
}

TEST_CASE("input: two gamepads sharing a device key each return to one of their players")
{
    input_fixture fixture{3};
    core::input& input = fixture.input;

    fixture.connect(1, "other");
    fixture.connect(2, "same-model");
    fixture.connect(3, "same-model");
    fixture.disconnect(2);
    fixture.disconnect(3);
    fixture.disconnect(1);

    // An unknown pad takes the player that last lost one, which leaves the same-model players to their pads.
    fixture.connect(4, "new");
    CHECK(input.gamepad_player(4) == 0);
    fixture.connect(5, "same-model");
    fixture.connect(6, "same-model");
    CHECK(input.gamepad_player(5) == 1);
    CHECK(input.gamepad_player(6) == 2);
}

TEST_CASE("input: a gamepad with no device key falls back to the player that most recently lost one")
{
    input_fixture fixture{3};
    core::input& input = fixture.input;

    fixture.connect(1);
    fixture.connect(2);
    fixture.connect(3);
    fixture.disconnect(1);
    fixture.disconnect(3);

    // Player 0 is the lowest free one, but player 2 lost its pad last.
    fixture.connect(4);
    CHECK(input.gamepad_player(4) == 2);
    // The fallback is spent once that player has a pad again: the next goes to the lowest free player.
    fixture.connect(5);
    CHECK(input.gamepad_player(5) == 0);
}

TEST_CASE("input: a gamepad moved with assign_gamepad returns to its new player after a reconnect")
{
    input_fixture fixture{3};
    core::input& input = fixture.input;

    fixture.connect(1, "pad-a");
    REQUIRE(input.gamepad_player(1) == 0);
    input.unassign_gamepad(1);
    REQUIRE(input.assign_gamepad(1, 2));

    fixture.disconnect(1);
    fixture.connect(2, "pad-a");
    CHECK(input.gamepad_player(2) == 2);
}

TEST_CASE("input: unassign_gamepad forgets the pairing, so a reconnect goes to the lowest free player")
{
    input_fixture fixture{3};
    core::input& input = fixture.input;

    fixture.connect(1, "pad-a");
    fixture.connect(2, "pad-b");
    fixture.connect(3, "pad-c");
    REQUIRE(input.gamepad_player(3) == 2);

    input.unassign_gamepad(1);
    input.unassign_gamepad(3);
    CHECK_FALSE(input.player_gamepad(2).has_value());
    fixture.disconnect(3);

    // Neither the device nor a disconnect steers pad c back to player 2.
    fixture.connect(4, "pad-c");
    CHECK(input.gamepad_player(4) == 0);
}

TEST_CASE("input: assign_gamepad refuses an unknown pad, an out-of-range player and a player that has one")
{
    input_fixture fixture{2};
    core::input& input = fixture.input;
    fixture.connect(1);
    fixture.connect(2);
    fixture.connect(3);
    REQUIRE(input.gamepad_player(3) == core::input::k_no_player);

    CHECK_FALSE(input.assign_gamepad(99, 0));
    CHECK_FALSE(input.assign_gamepad(3, 2));
    CHECK_FALSE(input.assign_gamepad(3, -1));
    CHECK_FALSE(input.assign_gamepad(3, 1));
    CHECK(input.gamepad_player(3) == core::input::k_no_player);

    // Re-assigning a pad to the player it already drives is a success that changes nothing.
    CHECK(input.assign_gamepad(1, 0));

    input.unassign_gamepad(2);
    CHECK(input.assign_gamepad(3, 1));
    CHECK(input.gamepad_player(3) == 1);
    CHECK(input.player_gamepad(1) == std::optional<std::uint32_t>{3});
}

TEST_CASE("input: each player's actions read only the devices assigned to that player")
{
    input_fixture fixture{2};
    core::input& input = fixture.input;
    input.bind_action("jump",
                      {core::action_binding::from_key(core::key_code::space),
                       core::action_binding::from_gamepad_button(core::gamepad_button_code::south)});

    fixture.connect(20);
    fixture.connect(21);

    fixture.button(21, core::gamepad_button_code::south, true);
    CHECK_FALSE(input.is_action_down(0, "jump"));
    CHECK(input.is_action_down(1, "jump"));
    input.begin_step();
    CHECK_FALSE(input.was_action_pressed(0, "jump"));
    CHECK(input.was_action_pressed(1, "jump"));

    // The keyboard starts on player 0.
    CHECK(input.keyboard_player() == 0);
    fixture.press(core::key_code::space);
    CHECK(input.is_action_down(0, "jump"));

    // Disconnecting a pad releases what it held for its player.
    fixture.disconnect(21);
    CHECK_FALSE(input.is_action_down(1, "jump"));
    input.begin_step();
    CHECK(input.was_action_released(1, "jump"));
}

TEST_CASE("input: moving the keyboard to another player releases what the previous one held")
{
    input_fixture fixture{2};
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});

    fixture.press(core::key_code::space);
    input.begin_step();
    REQUIRE(input.was_action_pressed(0, "jump"));

    input.assign_keyboard(1);
    CHECK(input.keyboard_player() == 1);
    CHECK_FALSE(input.is_action_down(0, "jump"));
    CHECK(input.is_action_down(1, "jump"));
    input.begin_step();
    CHECK(input.was_action_released(0, "jump"));

    // An out-of-range player is refused.
    input.assign_keyboard(5);
    CHECK(input.keyboard_player() == 1);
}

TEST_CASE("input: rebind_action replaces one player's bindings and leaves the others")
{
    input_fixture fixture{2};
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.rebind_action(1, "jump", {core::action_binding::from_key(core::key_code::j)});

    fixture.press(core::key_code::j);
    CHECK_FALSE(input.is_action_down(0, "jump"));
    input.assign_keyboard(1);
    CHECK(input.is_action_down(1, "jump"));
    fixture.release(core::key_code::j);

    fixture.press(core::key_code::space);
    CHECK_FALSE(input.is_action_down(1, "jump"));
}

TEST_CASE("input: binding overrides from settings replace the compiled bindings for every player")
{
    core::input_settings settings;
    settings.bindings["jump"] = {"key:k", "gamepad_button:north"};
    settings.bindings["broken"] = {"key:not_a_key"};
    input_fixture fixture{2, settings};
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.bind_action("broken", {core::action_binding::from_key(core::key_code::b)});

    fixture.press(core::key_code::space);
    CHECK_FALSE(input.is_action_down("jump"));
    fixture.press(core::key_code::k);
    CHECK(input.is_action_down("jump"));

    // An override with no usable entry keeps the compiled default.
    fixture.press(core::key_code::b);
    CHECK(input.is_action_down("broken"));
}

TEST_CASE("input: per-player rebinds survive a save and load of the user bindings file")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.path() / "bindings" / "input.json";

    {
        input_fixture fixture{2};
        core::input& input = fixture.input;
        input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
        input.bind_axis("move_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
        input.rebind_action(1,
                            "jump",
                            {core::action_binding::from_key(core::key_code::j),
                             core::action_binding::from_gamepad_axis(core::gamepad_axis_code::right_trigger,
                                                                     core::axis_sign::positive)});
        input.rebind_axis(
            1, "move_x", {core::axis_binding::from_key_pair(core::key_code::left, core::key_code::right)});
        REQUIRE(input.save_user_bindings(file));
    }

    // Only the rebinds are written, never the shared defaults.
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(file));
    CHECK(saved["players"].size() == 1);
    CHECK(saved["players"]["1"]["actions"]["jump"] == nlohmann::json{"key:j", "gamepad_axis:right_trigger+"});
    CHECK(saved["players"]["1"]["axes"]["move_x"] == nlohmann::json{"key_pair:left,right"});

    input_fixture fixture{2};
    core::input& input = fixture.input;
    // Loaded before the game binds its actions, as the engine does it.
    REQUIRE(input.load_user_bindings(file));
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.bind_axis("move_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});

    input.assign_keyboard(1);
    fixture.press(core::key_code::space);
    CHECK_FALSE(input.is_action_down(1, "jump"));
    fixture.press(core::key_code::j);
    CHECK(input.is_action_down(1, "jump"));
    fixture.press(core::key_code::right);
    CHECK(input.get_axis(1, "move_x") == 1.0f);

    // Player 0 kept the defaults.
    input.assign_keyboard(0);
    CHECK(input.is_action_down(0, "jump"));
    CHECK(input.get_axis(0, "move_x") == 0.0f);

    // Saving again writes the same document.
    const std::filesystem::path again = directory.path() / "again.json";
    REQUIRE(input.save_user_bindings(again));
    CHECK(nlohmann::json::parse(tests::read_file(again)) == saved);
}

TEST_CASE("input: a rebind's dead zone, scale and threshold survive a save and load of the user bindings file")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.path() / "input.json";

    {
        input_fixture fixture{1};
        core::input& input = fixture.input;
        input.bind_action("fire", {core::action_binding::from_key(core::key_code::space)});
        input.bind_axis("look_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
        input.rebind_action(0,
                            "fire",
                            {core::action_binding::from_gamepad_axis(
                                 core::gamepad_axis_code::right_trigger, core::axis_sign::positive, 0.75f),
                             core::action_binding::from_gamepad_axis(core::gamepad_axis_code::left_trigger,
                                                                     core::axis_sign::positive)});
        input.rebind_axis(0,
                          "look_x",
                          {core::axis_binding::from_gamepad_axis(core::gamepad_axis_code::right_x, 0.25f, 2.0f),
                           core::axis_binding::from_key_pair(core::key_code::left, core::key_code::right)});
        REQUIRE(input.save_user_bindings(file));
    }

    // A tuned binding is written as an object; one with the default tuning stays a bare string.
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(file));
    CHECK(saved["players"]["0"]["actions"]["fire"] ==
          nlohmann::json::parse(R"([{"binding": "gamepad_axis:right_trigger+", "threshold": 0.75},
                                    "gamepad_axis:left_trigger+"])"));
    CHECK(saved["players"]["0"]["axes"]["look_x"] ==
          nlohmann::json::parse(R"([{"binding": "gamepad_axis:right_x", "dead_zone": 0.25, "scale": 2.0},
                                    "key_pair:left,right"])"));

    input_fixture fixture{1};
    core::input& input = fixture.input;
    REQUIRE(input.load_user_bindings(file));
    input.bind_action("fire", {core::action_binding::from_key(core::key_code::space)});
    input.bind_axis("look_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
    fixture.connect(3);

    // The default threshold of 0.5 would already fire at 0.6; the saved 0.75 does not.
    fixture.axis(3, core::gamepad_axis_code::right_trigger, 0.6f);
    CHECK_FALSE(input.is_action_down("fire"));
    fixture.axis(3, core::gamepad_axis_code::right_trigger, 0.8f);
    CHECK(input.is_action_down("fire"));
    fixture.axis(3, core::gamepad_axis_code::right_trigger, 0.0f);
    fixture.axis(3, core::gamepad_axis_code::left_trigger, 0.6f);
    CHECK(input.is_action_down("fire"));
    fixture.axis(3, core::gamepad_axis_code::left_trigger, 0.0f);

    // Dead zone 0.25 (inside the default 0.15's live range) and scale 2: 0.625 is halfway from 0.25 to 1.
    fixture.axis(3, core::gamepad_axis_code::right_x, 0.2f);
    CHECK(input.get_axis("look_x") == 0.0f);
    fixture.axis(3, core::gamepad_axis_code::right_x, 0.625f);
    CHECK(input.get_axis("look_x") == doctest::Approx(1.0f));

    // Saving again writes the same document.
    const std::filesystem::path again = directory.path() / "again.json";
    REQUIRE(input.save_user_bindings(again));
    CHECK(nlohmann::json::parse(tests::read_file(again)) == saved);
}

TEST_CASE("input: a user bindings file of bare binding strings loads with the default tuning")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("input.json", R"({"players": {"0": {
        "actions": {"fire": ["gamepad_axis:right_trigger+", 7]},
        "axes": {"look_x": ["gamepad_axis:right_x"]}}}})");

    input_fixture fixture{1};
    core::input& input = fixture.input;
    REQUIRE(input.load_user_bindings(file));
    input.bind_action("fire", {core::action_binding::from_key(core::key_code::space)});
    input.bind_axis("look_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
    fixture.connect(3);

    fixture.axis(3, core::gamepad_axis_code::right_trigger, 0.6f);
    CHECK(input.is_action_down("fire"));
    // The default dead zone of 0.15 and scale of 1: 0.575 is halfway from 0.15 to 1.
    fixture.axis(3, core::gamepad_axis_code::right_x, 0.575f);
    CHECK(input.get_axis("look_x") == doctest::Approx(0.5f));
}

TEST_CASE("input: a missing or malformed user bindings file is refused")
{
    tests::temporary_directory directory;
    input_fixture fixture;
    CHECK_FALSE(fixture.input.load_user_bindings(directory.path() / "missing.json"));
    CHECK_FALSE(fixture.input.load_user_bindings(directory.write_file("broken.json", "{ \"players\": ")));
    CHECK_FALSE(fixture.input.load_user_bindings(directory.write_file("shape.json", R"({"players": []})")));
}

TEST_CASE("input: an input context that blocks lower layers hides every action it does not list")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.bind_action("pause", {core::action_binding::from_key(core::key_code::escape)});
    fixture.press(core::key_code::space);
    fixture.press(core::key_code::escape);

    input.push_context(core::input_context{"menu", {"pause"}, {}, true});
    CHECK(input.top_context() == "menu");
    CHECK_FALSE(input.is_action_down("jump"));
    CHECK(input.is_action_down("pause"));

    input.pop_context();
    CHECK(input.top_context().empty());
    CHECK(input.is_action_down("jump"));
}

TEST_CASE("input: a player's rebinds reset to the shared bindings, which a save leaves out")
{
    tests::temporary_directory directory;
    input_fixture fixture{2};
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.bind_axis("move_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
    input.rebind_action(0, "jump", {core::action_binding::from_key(core::key_code::j)});
    input.rebind_action(1, "jump", {core::action_binding::from_key(core::key_code::k)});
    input.rebind_axis(0, "move_x", {core::axis_binding::from_key_pair(core::key_code::left, core::key_code::right)});
    CHECK(input.prompt(0, "jump") == "key_j");

    const std::uint64_t before = input.prompt_revision();
    input.reset_bindings(0);
    CHECK(input.prompt_revision() != before);
    CHECK(input.prompt(0, "jump") == "key_space");
    fixture.press(core::key_code::d);
    CHECK(input.get_axis(0, "move_x") == doctest::Approx(1.0f));
    // The other player keeps its own.
    CHECK(input.prompt(1, "jump") == "key_k");

    const std::filesystem::path file = directory.path() / "bindings.json";
    REQUIRE(input.save_user_bindings(file));
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(file));
    CHECK(saved["players"].size() == 1);
    CHECK(saved["players"].contains("1"));
}

TEST_CASE("input: a save keeps the saved rebinds whose action is not bound yet")
{
    tests::temporary_directory directory;
    const std::filesystem::path file =
        directory.write_file("bindings.json",
                             R"({"players": {"0": {"actions": {"jump": ["key:j"], "pause": ["key:p"]},
                              "axes": {"look": [{"binding": "gamepad_axis:right_x", "scale": 2.0}]}},
                        "5": {"actions": {"jump": ["key:k"]}}}})");
    input_fixture fixture{2};
    core::input& input = fixture.input;
    REQUIRE(input.load_user_bindings(file));
    // A menu binds and rebinds pause and saves; jump and look are bound by a level not loaded yet.
    input.bind_action("pause", {core::action_binding::from_key(core::key_code::escape)});
    CHECK(input.prompt(0, "pause") == "key_p");
    input.rebind_action(0, "pause", {core::action_binding::from_key(core::key_code::q)});
    REQUIRE(input.save_user_bindings(file));

    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(file));
    const nlohmann::json& player = saved["players"]["0"];
    CHECK(player["actions"]["pause"] == nlohmann::json{"key:q"});
    CHECK(player["actions"]["jump"] == nlohmann::json{"key:j"});
    CHECK(player["axes"]["look"][0]["binding"] == "gamepad_axis:right_x");
    CHECK(player["axes"]["look"][0]["scale"] == 2.0);
    // A player past this game's count keeps its rebinds too: the file is shared.
    CHECK(saved["players"]["5"]["actions"]["jump"] == nlohmann::json{"key:k"});
    CHECK(std::distance(std::filesystem::directory_iterator{directory.path()}, std::filesystem::directory_iterator{}) ==
          1);
}

TEST_CASE("input: a player's rebind outlives the action bound again, and a save keeps it")
{
    tests::temporary_directory directory;
    const std::filesystem::path file =
        directory.write_file("bindings.json", R"({"players": {"0": {"actions": {"jump": ["key:a"]}}}})");
    input_fixture fixture{1};
    core::input& input = fixture.input;
    REQUIRE(input.load_user_bindings(file));
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    CHECK(input.prompt(0, "jump") == "key_a");
    // The player rebinds jump in a menu and saves; the level is loaded again and binds jump again.
    input.rebind_action(0, "jump", {core::action_binding::from_key(core::key_code::b)});
    REQUIRE(input.save_user_bindings(file));
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    CHECK(input.prompt(0, "jump") == "key_b");
    REQUIRE(input.save_user_bindings(file));
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(file));
    CHECK(saved["players"]["0"]["actions"]["jump"] == nlohmann::json{"key:b"});
    // A reset goes back to the shared bindings, which a later bind keeps.
    input.reset_bindings(0);
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    CHECK(input.prompt(0, "jump") == "key_space");

    // An axis rebound the same way keeps its rebind across a bind too.
    input.bind_axis("move_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
    input.rebind_axis(0, "move_x", {core::axis_binding::from_key_pair(core::key_code::left, core::key_code::right)});
    input.bind_axis("move_x", {core::axis_binding::from_key_pair(core::key_code::a, core::key_code::d)});
    fixture.press(core::key_code::right);
    CHECK(input.get_axis(0, "move_x") == doctest::Approx(1.0f));
    fixture.release(core::key_code::right);
    fixture.press(core::key_code::d);
    CHECK(input.get_axis(0, "move_x") == doctest::Approx(0.0f));
    REQUIRE(input.save_user_bindings(file));
    const nlohmann::json again = nlohmann::json::parse(tests::read_file(file));
    CHECK(again["players"]["0"]["axes"]["move_x"] == nlohmann::json{"key_pair:left,right"});
}

TEST_CASE("input: an empty bindings file is saved over, as a missing one is")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("bindings.json", "");
    input_fixture fixture{1};
    core::input& input = fixture.input;
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.rebind_action(0, "jump", {core::action_binding::from_key(core::key_code::b)});
    REQUIRE(input.save_user_bindings(file));
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(file));
    CHECK(saved["players"]["0"]["actions"]["jump"] == nlohmann::json{"key:b"});
}

TEST_CASE("input: a bindings file that does not read is left as it is by a save")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("bindings.json", "{ not json");
    input_fixture fixture{1};
    core::input& input = fixture.input;
    CHECK_FALSE(input.load_user_bindings(file));
    input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    input.rebind_action(0, "jump", {core::action_binding::from_key(core::key_code::b)});
    CHECK_FALSE(input.save_user_bindings(file));
    CHECK(tests::read_file(file) == "{ not json");
}

TEST_CASE("input: resetting an action rebound but never bound drops it")
{
    input_fixture fixture{1};
    core::input& input = fixture.input;
    input.rebind_action(0, "dash", {core::action_binding::from_key(core::key_code::d)});
    fixture.press(core::key_code::d);
    CHECK(input.is_action_down(0, "dash"));
    input.reset_bindings(0);
    CHECK_FALSE(input.is_action_down(0, "dash"));
}

TEST_CASE("input: a prompt shows the binding of the device the player used last, and follows a rebind")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("jump",
                      {core::action_binding::from_key(core::key_code::space),
                       core::action_binding::from_gamepad_button(core::gamepad_button_code::south)});
    input.bind_action(
        "aim",
        {core::action_binding::from_gamepad_axis(core::gamepad_axis_code::left_trigger, core::axis_sign::positive)});
    // Until a device is used, the keyboard and mouse.
    CHECK(input.last_device() == core::last_input_device{});
    CHECK(input.prompt(0, "jump") == "key_space");
    // An action with no binding on that device shows the other device's.
    CHECK(input.prompt(0, "aim") == "gamepad_left_trigger_positive");
    CHECK(input.prompt(0, "missing").empty());

    fixture.bus.emit<core::gamepad_connected>(7u, std::string{"pad"}, core::gamepad_family::playstation);
    const std::uint64_t before = input.prompt_revision();
    fixture.button(7, core::gamepad_button_code::east, true);
    CHECK(input.last_device() ==
          core::last_input_device{core::input_device::gamepad, core::gamepad_family::playstation});
    CHECK(input.prompt_revision() != before);
    CHECK(input.prompt(0, "jump") == "playstation_south");
    CHECK(input.prompt(0, "aim") == "playstation_left_trigger_positive");

    // A stick resting near the middle is no use of the pad; the keyboard takes the prompts back.
    fixture.press(core::key_code::a);
    fixture.axis(7, core::gamepad_axis_code::left_x, 0.2f);
    CHECK(input.last_device().device == core::input_device::keyboard_mouse);
    CHECK(input.prompt(0, "jump") == "key_space");

    const std::uint64_t bound = input.prompt_revision();
    input.rebind_action(0, "jump", {core::action_binding::from_key(core::key_code::f)});
    CHECK(input.prompt_revision() != bound);
    CHECK(input.prompt(0, "jump") == "key_f");
    CHECK(core::prompt_icon(core::action_binding::from_mouse_button(core::mouse_key_code::right),
                            core::gamepad_family::unknown) == "mouse_right");
    CHECK(core::gamepad_family_name(core::gamepad_family::nintendo) == "nintendo");
}

TEST_CASE("input: touches report each finger once a frame, with its motion and its press and lift")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    CHECK(input.touches().empty());

    fixture.bus.emit<core::finger_down>(3u, 10.0f, 20.0f);
    fixture.bus.emit<core::finger_motion>(3u, 14.0f, 23.0f, 4.0f, 3.0f);
    fixture.bus.emit<core::finger_down>(5u, 100.0f, 200.0f);
    // Not latched until the frame ends.
    CHECK(input.touches().empty());
    input.end_frame();
    REQUIRE(input.touches().size() == 2);
    const core::touch_point first = input.touches()[0];
    CHECK(first.id == 3);
    CHECK(first.position == core::math::vec2{14.0f, 23.0f});
    CHECK(first.delta == core::math::vec2{4.0f, 3.0f});
    CHECK(first.pressed);
    CHECK_FALSE(first.released);
    CHECK(input.touches()[1].id == 5);

    // Held still for a frame: still listed, no motion, no press.
    fixture.bus.emit<core::finger_up>(5u, 102.0f, 200.0f);
    input.end_frame();
    REQUIRE(input.touches().size() == 2);
    CHECK_FALSE(input.touches()[0].pressed);
    CHECK(input.touches()[0].delta == core::math::vec2{});
    CHECK(input.touches()[1].released);
    CHECK(input.touches()[1].position == core::math::vec2{102.0f, 200.0f});
    CHECK(input.touches()[1].delta == core::math::vec2{2.0f, 0.0f});

    // A lifted finger is gone the frame after.
    input.end_frame();
    REQUIRE(input.touches().size() == 1);
    CHECK(input.touches()[0].id == 3);

    // A tap within one frame reports both its press and its lift.
    fixture.bus.emit<core::finger_down>(8u, 1.0f, 1.0f);
    fixture.bus.emit<core::finger_up>(8u, 1.0f, 1.0f);
    input.end_frame();
    REQUIRE(input.touches().size() == 2);
    CHECK(input.touches()[1].pressed);
    CHECK(input.touches()[1].released);
}

TEST_CASE("input: a finger the UI takes is left out of the touches")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.set_pointer_claim([](core::mouse_key_code button, const core::math::vec2& position)
                            { return button == core::mouse_key_code::left && position.x < 50.0f; });
    fixture.bus.emit<core::finger_down>(1u, 10.0f, 10.0f);
    fixture.bus.emit<core::finger_down>(2u, 90.0f, 10.0f);
    fixture.bus.emit<core::finger_motion>(1u, 12.0f, 10.0f, 2.0f, 0.0f);
    input.end_frame();
    REQUIRE(input.touches().size() == 1);
    CHECK(input.touches()[0].id == 2);
}

TEST_CASE("input: the mouse the OS makes from a finger drives gameplay unless turned off")
{
    input_fixture fixture;
    core::input& input = fixture.input;
    input.bind_action("fire", {core::action_binding::from_mouse_button(core::mouse_key_code::left)});
    CHECK(input.touch_drives_mouse());

    fixture.bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 5.0f, 6.0f, true);
    input.begin_step();
    CHECK(input.was_action_pressed("fire"));
    CHECK(input.mouse_position() == core::math::vec2{5.0f, 6.0f});

    // Turned off while held, its release still lands, so nothing stays pressed.
    input.set_touch_drives_mouse(false);
    fixture.bus.emit<core::mouse_key_up>(core::mouse_key_code::left, 7.0f, 8.0f, true);
    input.begin_step();
    CHECK(input.was_action_released("fire"));
    CHECK(input.mouse_position() == core::math::vec2{5.0f, 6.0f});

    fixture.bus.emit<core::mouse_move>(3.0f, 3.0f, 8.0f, 9.0f, true);
    fixture.bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 8.0f, 9.0f, true);
    input.begin_step();
    input.end_frame();
    CHECK_FALSE(input.is_action_down("fire"));
    CHECK(input.mouse_position() == core::math::vec2{5.0f, 6.0f});
    CHECK(input.mouse_delta() == core::math::vec2{});

    // A real mouse is read as ever.
    fixture.bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 1.0f, 2.0f);
    CHECK(input.is_action_down("fire"));
}
