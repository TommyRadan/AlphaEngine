// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <string>
#include <variant>

#include <core/input.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// The gameplay framework from Lua: the gameplay table, players, pawns and the camera manager, and a game mode written
// in Lua. The engine is constructed without init, with its input, its script host, its scenes and its gameplay
// framework up; each frame runs the scenes' update and the framework's camera, as the scheduler would.

namespace
{
    namespace math = core::math;

    struct engine_fixture
    {
        explicit engine_fixture(const runtime::gameplay::gameplay_settings& gameplay = {})
        {
            engine.input->init(*engine.events, core::input_settings{});
            engine.scripts->init(engine.services());
            engine.scenes->init();
            engine.gameplay->init(engine.services(), gameplay);
        }

        ~engine_fixture()
        {
            engine.gameplay->quit();
            engine.scenes->quit();
            engine.scripts->quit();
            engine.input->quit();
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;

        runtime::scene& scene()
        {
            return engine.scenes->persistent_scene();
        }

        // One frame: the scenes' update, the deferred commands, the settled matrices, the gameplay camera.
        void frame(double seconds)
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
            engine.gameplay->update_camera(seconds);
        }

        runtime::node& pawn(const char* name)
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.add_component(runtime::pawn_component{});
            return made;
        }

        runtime::node& camera(const char* name, const math::vec3& position)
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.transform.set_position(position);
            made.add_component(
                runtime::camera_component{std::make_unique<rendering_engine::perspective_camera>(1.0f, 1.5f)});
            return made;
        }

        runtime::node& spawn_point(const char* name, const math::vec3& position)
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.transform.set_position(position);
            made.add_component(runtime::spawn_point_component{});
            return made;
        }

        runtime::lua_behavior* attach(const std::string& name, const std::string& file, const std::string& text)
        {
            const std::string path = directory.write_file(file, text).string();
            runtime::node& owner = scene().create_node(core::string_id{name});
            return runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, path);
        }

        tests::temporary_directory directory;
        runtime::engine engine{runtime::engine_settings{}};
    };

    std::string text(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const std::string* held = std::get_if<std::string>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }

    bool flag(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const bool* held = std::get_if<bool>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }

    constexpr const char* k_director = R"(
local director = { properties = { problems = "", done = false } }

local function check(self, condition, what)
    if not condition then
        self.problems = self.problems .. what .. "; "
    end
end

local function near(a, b)
    return (a - b):length() < 0.001
end

function director:on_start()
    local scene = self.node:scene()
    self.a = scene:find("a")
    self.b = scene:find("b")
    self.near = scene:find("near")
    self.far = scene:find("far")
    self.step = 0

    check(self, gameplay.player_count() == 1, "one player")
    check(self, gameplay.player(1) == nil, "no second player")
    local player = gameplay.player(0)
    self.player = player
    check(self, player ~= nil and player.index == 0, "player 0")

    check(self, player:possess(self.a), "possess a")
    check(self, player:pawn() == self.a, "the player's pawn is a")
    check(self, gameplay.controller_of(self.a) == player, "a's controller is the player")
    check(self, self.a:pawn():player() == player, "a's pawn knows its player")

    check(self, player:possess(self.b), "switch to b")
    check(self, player:pawn() == self.b, "the player's pawn is b")
    check(self, gameplay.controller_of(self.a) == nil, "a has no controller")
    check(self, self.a:pawn():player() == nil, "a's pawn has no player")

    -- A pawn's input, written by a script as a controller writes it.
    self.a:pawn():set_move(0.5, -1)
    check(self, self.a:pawn():move().x == 0.5 and self.a:pawn():move().y == -1, "a pawn's movement")
    self.a:pawn():set_action("fire", true, true)
    check(self, self.a:pawn():action_down("fire") and self.a:pawn():action_pressed("fire"), "a pawn's action")
    check(self, not self.a:pawn():action_released("fire"), "a pawn's action is not released")
    check(self, self.a:spawn_point() == nil, "a is no spawn point")

    -- The input a controller reads.
    check(self, player:input().move_y == "move_forward", "the default forward axis")
    player:set_input({ actions = { "jump", "fire" } })
    check(self, #player:input().actions == 2 and player:input().move_x == "move_right", "the input names")

    check(self, not pcall(gameplay.set_view_target, self.near, 1, "wobbly"), "an unknown easing curve")
    gameplay.set_view_target(self.near)
end

function director:on_update(dt)
    self.step = self.step + 1
    if self.step == 2 then
        check(self, gameplay.view_target() == self.near, "the view target is near")
        check(self, not gameplay.blending(), "a cut to near")
        check(self, gameplay.view() ~= nil and near(gameplay.view().position, vec3(0, 0, 0)), "the view at near")
        check(self, gameplay.camera() ~= nil, "the gameplay camera")
        -- An input player and a gameplay player, both held across hooks, each keep their own methods.
        local seat = input.player(0)
        check(self, seat.index == 0 and not seat:action("jump"), "input player 0")
        check(self, self.player:pawn() == self.b and self.player:input().move_x == "move_right", "player 0 held across hooks")
        gameplay.set_view_target(self.far, 1.0, "linear")
    elseif self.step == 3 then
        check(self, gameplay.view_target() == self.far, "the view target is far")
        check(self, gameplay.blending(), "blending to far")
        check(self, math.abs(gameplay.blend_progress() - 0.25) < 0.001, "a quarter of the blend")
        check(self, near(gameplay.view().position, vec3(2, 0, 0)), "the view a quarter of the way")
    elseif self.step == 6 then
        check(self, not gameplay.blending(), "the blend is over")
        check(self, near(gameplay.view().position, vec3(8, 0, 0)), "the view at far")
        gameplay.set_view_target(nil)
        self.done = true
    end
end

return director
)";

    constexpr const char* k_mode = R"(
local mode = { properties = { log = "" } }

local function note(self, text)
    self.log = self.log .. text .. ";"
end

function mode:on_game_start()
    note(self, "start " .. self.node.name)
    gameplay.state().phase = "warmup"
    gameplay.state().values:set("round", 1)
    gameplay.start_players()
end

function mode:can_possess(player, pawn)
    return pawn.name ~= "locked"
end

function mode:on_possessed(player, pawn)
    note(self, "possessed " .. player.index .. " " .. pawn.name)
end

function mode:on_unpossessed(player, pawn)
    note(self, "unpossessed " .. player.index .. " " .. pawn.name)
end

function mode:choose_spawn_point(player, candidates)
    return candidates[#candidates]
end

function mode:make_pawn(player, point, prefab)
    local made = point:scene():create_node("made" .. player.index)
    made:add_component("pawn", {})
    return made
end

function mode:on_player_spawned(player, pawn)
    note(self, "spawned " .. player.index .. " " .. pawn.name)
end

function mode:on_game_end()
    note(self, "end")
end

return mode
)";
} // namespace

TEST_CASE("lua gameplay: a script switches the possessed pawn and blends between two cameras")
{
    engine_fixture fixture;
    runtime::node& a = fixture.pawn("a");
    runtime::node& b = fixture.pawn("b");
    fixture.camera("near", math::vec3{0.0f, 0.0f, 0.0f});
    fixture.camera("far", math::vec3{8.0f, 0.0f, 0.0f});
    fixture.engine.gameplay->update(0.0);
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", k_director);
    REQUIRE(director != nullptr);

    for (int frame = 0; frame < 6; ++frame)
    {
        fixture.frame(0.25);
    }
    CHECK_FALSE(director->has_failed());
    CHECK(text(*director, "problems") == "");
    CHECK(flag(*director, "done"));
    CHECK(fixture.engine.gameplay->player(0)->pawn() == &b);
    CHECK(fixture.engine.gameplay->controller_of(a) == nullptr);
    // A pawn's input written from Lua is the pawn component's.
    CHECK(a.get_component<runtime::pawn_component>()->move().x == doctest::Approx(0.5f));
}

TEST_CASE("lua gameplay: a game mode written in Lua answers the framework's hooks")
{
    tests::temporary_directory scripts;
    runtime::gameplay::gameplay_settings settings;
    settings.game_mode = scripts.write_file("mode.lua", k_mode).string();
    settings.players = 2;
    engine_fixture fixture{settings};
    runtime::node& hero = fixture.pawn("hero");
    hero.get_component<runtime::pawn_component>()->auto_possess = 0;
    runtime::node& locked = fixture.pawn("locked");
    fixture.spawn_point("first", math::vec3{1.0f, 0.0f, 0.0f});
    runtime::node& last = fixture.spawn_point("last", math::vec3{0.0f, 6.0f, 0.0f});
    fixture.engine.scenes->propagate_transforms();

    runtime::gameplay::game_framework& game = *fixture.engine.gameplay;
    game.update(0.0);
    runtime::node* mode = game.mode_node();
    REQUIRE(mode != nullptr);
    auto* rules = mode->get_component<runtime::behavior_component>()->get_as<runtime::lua_behavior>();
    REQUIRE(rules != nullptr);
    CHECK(game.player_count() == 2);
    CHECK(game.player(0)->pawn() == &hero);
    CHECK(game.state().phase == "warmup");
    CHECK(game.state().values.get_number("round") == doctest::Approx(1.0));

    // The script refuses the possession of the locked pawn.
    CHECK_FALSE(game.player(1)->possess(locked));

    // It chooses where a player spawns and makes the pawn.
    runtime::node* made = game.player(1)->spawn();
    REQUIRE(made != nullptr);
    CHECK(made->name() == core::string_id{"made1"});
    CHECK(made->world_position().y == doctest::Approx(last.world_position().y));
    CHECK(game.controller_of(*made) == game.player(1));

    CHECK(game.player(0)->possess(*made));
    CHECK_FALSE(rules->has_failed());
    CHECK(text(*rules, "log") == "start game_mode;possessed 0 hero;possessed 1 made1;spawned 1 made1;"
                                 "unpossessed 1 made1;unpossessed 0 hero;possessed 0 made1;");
}
