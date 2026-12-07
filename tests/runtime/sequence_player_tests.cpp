// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include <assets/sequence.hpp>
#include <core/math/vec3.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// A sequence player poses its sequence's nodes, cuts between its cameras
// and fires its keys as the engine's sequences system advances it. The
// engine is constructed without init, with only its script host and scenes
// up, as in camera_cut_tests.cpp; the cases advance the players by hand,
// as the system would, since the engine's clock is never ticked.

namespace
{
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

        runtime::node& node(const char* name)
        {
            runtime::node* found = scene().find(core::string_id{name});
            REQUIRE(found != nullptr);
            return *found;
        }

        // One frame: the scripts' updates, then the sequence players advanced by @p seconds, as the scheduler
        // runs them.
        void frame(float seconds = 0.0f)
        {
            engine.scenes->update();
            runtime::tick_sequence_players(*engine.scenes, seconds);
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
            runtime::extract_render_proxies(*engine.scenes);
        }

        runtime::engine engine{runtime::engine_settings{}};
        tests::temporary_directory directory;
    };

    runtime::camera_component& add_camera(runtime::node& owner, int priority)
    {
        owner.add_component(
            runtime::camera_component{std::make_unique<rendering_engine::perspective_camera>(1.0f, 1.5f)});
        runtime::camera_component& camera = *owner.get_component<runtime::camera_component>();
        camera.get()->set_priority(priority);
        return camera;
    }

    template<typename T>
    T property(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const T* held = std::get_if<T>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }

    // Two seconds: a node moved along x, a cut from one camera to another at
    // 1, a door hidden at 1.5, and events at 0, 0.5 and the end.
    constexpr const char* k_sequence = R"({
        "format": "alphaengine.sequence",
        "version": 1,
        "length": 2.0,
        "tracks": [
            { "type": "transform", "target": "mover", "keys": [
                { "time": 0.0, "position": [0, 0, 0] }, { "time": 2.0, "position": [4, 0, 0] } ] },
            { "type": "camera", "keys": [ { "time": 0.0, "camera": "camera_a" }, { "time": 1.0, "camera": "camera_b" } ] },
            { "type": "active", "target": "door", "keys": [ { "time": 1.5, "active": false } ] },
            { "type": "event", "keys": [ { "time": 0.0, "event": "begun" }, { "time": 0.5, "event": "halfway" },
                                         { "time": 2.0, "event": "done" } ] }
        ]
    })";

    // Plays the sequence from its own node when it starts, and counts the events it hears.
    constexpr const char* k_director = R"(
local director = { properties = { sequence = "", begun = 0, halfway = 0, halfway_time = -1, done = 0,
                                  heard_from = "", playing = false, time = -1, length = -1 } }
function director:on_start()
    events.on("begun", function() self.begun = self.begun + 1 end)
    events.on("halfway", function(payload)
        self.halfway = self.halfway + 1
        self.halfway_time = payload.time
        self.heard_from = payload.sequence.name
    end)
    events.on("done", function() self.done = self.done + 1 end)
    self.node:add_component("sequence_player", { sequence = self.sequence, autoplay = true })
end
function director:on_update()
    local player = self.node:get_component("sequence_player")
    self.playing = player:is_playing()
    self.time = player:time()
    self.length = player:length()
end
return director
)";
} // namespace

TEST_CASE("sequence player: a sequence moves a node, cuts between cameras, hides a node and emits its events")
{
    engine_fixture fixture;
    const std::string path = fixture.directory.write_file("intro.sequence.json", k_sequence).generic_string();
    const std::string script = fixture.directory.write_file("director.lua", k_director).generic_string();
    runtime::node& mover = fixture.scene().create_node(core::string_id{"mover"});
    runtime::node& door = fixture.scene().create_node(core::string_id{"door"});
    runtime::camera_component& camera_a = add_camera(fixture.scene().create_node(core::string_id{"camera_a"}), 3);
    runtime::camera_component& camera_b = add_camera(fixture.scene().create_node(core::string_id{"camera_b"}), 5);
    runtime::node& director_node = fixture.scene().create_node(core::string_id{"director"});
    runtime::lua_behavior* director =
        runtime::add_behavior<runtime::lua_behavior>(director_node, *fixture.engine.scripts, script);
    REQUIRE(director != nullptr);
    REQUIRE(director->set_property("sequence", runtime::field_value{path}));

    // The script starts and adds the player, which plays from its first frame of game time.
    fixture.frame();
    runtime::sequence_player_component* player = director_node.get_component<runtime::sequence_player_component>();
    REQUIRE(player != nullptr);
    REQUIRE(player->sequence() != nullptr);
    CHECK(player->reference() == path);
    CHECK(player->autoplay());

    fixture.frame(0.25f);
    CHECK(player->playing());
    CHECK(property<float>(*director, "begun") == 1.0f);
    CHECK(mover.transform.get_position().x == doctest::Approx(0.5f));
    CHECK(camera_a.get()->get_priority() == runtime::sequence_camera_priority);
    CHECK(camera_a.cut_revision() == 1);
    CHECK(camera_b.get()->get_priority() == 5);

    fixture.frame(0.5f);
    CHECK(property<float>(*director, "halfway") == 1.0f);
    CHECK(property<float>(*director, "halfway_time") == doctest::Approx(0.5f));
    CHECK(property<std::string>(*director, "heard_from") == "director");
    CHECK(property<bool>(*director, "playing"));
    CHECK(property<float>(*director, "time") == doctest::Approx(0.25f));
    CHECK(property<float>(*director, "length") == doctest::Approx(2.0f));

    // The cut at 1: the first camera back to its own priority, the second raised, each with a cut.
    fixture.frame(0.5f);
    CHECK(camera_a.get()->get_priority() == 3);
    CHECK(camera_b.get()->get_priority() == runtime::sequence_camera_priority);
    CHECK(camera_b.cut_revision() == 1);
    CHECK(door.is_active());

    fixture.frame(0.5f);
    CHECK_FALSE(door.is_active());
    CHECK(property<float>(*director, "done") == 0.0f);

    // Past the end: the last pose held, the last event fired once, the cameras put back.
    fixture.frame(1.0f);
    CHECK_FALSE(player->playing());
    CHECK(player->time() == doctest::Approx(2.0f));
    CHECK(mover.transform.get_position().x == doctest::Approx(4.0f));
    CHECK(property<float>(*director, "done") == 1.0f);
    CHECK(camera_b.get()->get_priority() == 5);
    fixture.frame(1.0f);
    CHECK(property<float>(*director, "done") == 1.0f);
    CHECK(property<float>(*director, "halfway") == 1.0f);

    // Played again, it starts over, and its keys at 0 fire again.
    player->play();
    fixture.frame(0.1f);
    CHECK(player->playing());
    CHECK(property<float>(*director, "begun") == 2.0f);
    CHECK(camera_a.get()->get_priority() == runtime::sequence_camera_priority);

    // Stopped: back at 0, the camera put back, the nodes where they were.
    player->stop();
    CHECK(player->time() == 0.0f);
    CHECK(camera_a.get()->get_priority() == 3);
    CHECK(mover.transform.get_position().x == doctest::Approx(0.2f));
}

TEST_CASE("sequence player: seeking poses the sequence at once and fires only the keys after it; a loop wraps")
{
    engine_fixture fixture;
    std::string error;
    std::optional<assets::sequence> sequence = assets::parse_sequence(k_sequence, "intro.sequence.json", error);
    REQUIRE(sequence.has_value());
    runtime::node& mover = fixture.scene().create_node(core::string_id{"mover"});
    runtime::node& door = fixture.scene().create_node(core::string_id{"door"});
    runtime::node& owner = fixture.scene().create_node(core::string_id{"player"});
    owner.add_component(
        runtime::sequence_player_component{std::make_shared<const assets::sequence>(std::move(*sequence))});
    runtime::sequence_player_component& player = *owner.get_component<runtime::sequence_player_component>();

    // Not playing on its own without autoplay.
    fixture.frame(0.5f);
    CHECK_FALSE(player.playing());
    CHECK(player.time() == 0.0f);

    player.seek(1.75f);
    CHECK(mover.transform.get_position().x == doctest::Approx(3.5f));
    CHECK_FALSE(door.is_active());
    CHECK_FALSE(player.playing());

    // Looping, it wraps to the start and poses from there.
    player.set_loop(true);
    player.play();
    fixture.frame(0.5f);
    CHECK(player.playing());
    CHECK(player.time() == doctest::Approx(0.25f));
    CHECK(mover.transform.get_position().x == doctest::Approx(0.5f));

    // The editor's pose, without a player: the state tracks and the camera it names.
    CHECK(runtime::pose_sequence(owner, *player.sequence(), 1.25f) == "camera_b");
    CHECK(mover.transform.get_position().x == doctest::Approx(2.5f));
    CHECK(runtime::pose_sequence(owner, *player.sequence(), 0.0f) == "camera_a");

    // A speed below 0 is taken as 0.
    player.set_speed(-1.0f);
    CHECK(player.speed() == 0.0f);
}

TEST_CASE("sequence player: registered with its sequence as an asset reference and its settings; a file loads by path")
{
    const runtime::type_info* type = runtime::default_type_registry().find(std::string_view{"sequence_player"});
    REQUIRE(type != nullptr);
    const runtime::field_info* field = type->find_field("sequence");
    REQUIRE(field != nullptr);
    CHECK(field->kind == runtime::field_kind::asset_ref);
    CHECK(field->asset_type == "sequence");
    CHECK(type->find_field("autoplay") != nullptr);
    CHECK(type->find_field("loop") != nullptr);
    CHECK(type->find_field("speed") != nullptr);

    tests::temporary_directory directory;
    const std::string path = directory.write_file("intro.sequence.json", k_sequence).generic_string();
    std::string error;
    const std::shared_ptr<const assets::sequence> loaded = runtime::load_sequence(path, nullptr, &error);
    REQUIRE_MESSAGE(loaded != nullptr, error);
    CHECK(loaded->tracks.size() == 4);
    CHECK(runtime::load_sequence(path + ".missing", nullptr, &error) == nullptr);
    CHECK(error.find("cannot read") != std::string::npos);
    CHECK(runtime::load_sequence("0123456789abcdef0123456789abcdef", nullptr, &error) == nullptr);
    CHECK(error.find("no asset database") != std::string::npos);
    const std::string broken = directory.write_file("broken.sequence.json", "{}").generic_string();
    CHECK(runtime::load_sequence(broken, nullptr, &error) == nullptr);
    CHECK(error.find("not a sequence") != std::string::npos);
}
