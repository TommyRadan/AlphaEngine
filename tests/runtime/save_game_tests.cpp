// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/components/behavior_component.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#endif

// The save games run against an engine constructed without being
// initialised (no window, GPU or audio device), with its scenes, its I/O
// thread and, with scripting, its script host up.

namespace
{
    using json = nlohmann::ordered_json;

    // A component a save carries (registered with saved()).
    struct save_test_counter
    {
        std::int64_t count{0};
        std::string label;
    };

    // A component a save does not carry.
    struct save_test_unsaved
    {
        std::int64_t value{0};
    };

    struct engine_fixture
    {
        engine_fixture()
        {
#if ALPHA_WITH_SCRIPTING
            engine.scripts->init(engine.services());
#endif
            engine.scenes->init();
            engine.saves->init(engine.services(), directory.path() / "saves");
        }

        ~engine_fixture()
        {
            engine.saves->quit();
            engine.scenes->quit();
#if ALPHA_WITH_SCRIPTING
            engine.scripts->quit();
#endif
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;

        // One frame of the scene work, as the scheduler runs it.
        void frame()
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
        }

        runtime::scene& load_level(const std::filesystem::path& path)
        {
            runtime::scene* loaded = runtime::load_scene(*engine.scenes, path);
            REQUIRE(loaded != nullptr);
            return *loaded;
        }

        runtime::save_games& saves()
        {
            return *engine.saves;
        }

        runtime::scene& level()
        {
            runtime::scene* found = engine.scenes->find(core::string_id{"level"});
            REQUIRE(found != nullptr);
            return *found;
        }

        tests::temporary_directory directory;
        runtime::engine engine{runtime::engine_settings{}};
    };

    // A level of five top-level nodes: "crate", "door" and "coin" marked for
    // saves, "coin" twice under "coins" (the second one the save key
    // "coins/coin#1"), and "scenery", which is not marked.
    constexpr const char* k_level = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {"id": 1, "name": "crate", "parent": null, "active": true,
         "transform": {"position": [1, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "save", "fields": {}},
                        {"type": "save_test_counter", "fields": {"count": 1, "label": "wood"}},
                        {"type": "save_test_unsaved", "fields": {"value": 5}}]},
        {"id": 2, "name": "door", "parent": null, "active": true,
         "transform": {"position": [0, 4, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "save", "fields": {"id": "front_door", "transform": false}}]},
        {"id": 3, "name": "coins", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}},
        {"id": 4, "name": "coin", "parent": 3, "active": true,
         "transform": {"position": [0, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "save", "fields": {}}]},
        {"id": 5, "name": "coin", "parent": 3, "active": true,
         "transform": {"position": [0, 0, 2], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "save", "fields": {}}]},
        {"id": 6, "name": "scenery", "parent": null, "active": true,
         "transform": {"position": [9, 9, 9], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}
    ]
}
)";

    runtime::node& child(runtime::node& parent, std::string_view name, std::size_t occurrence = 0)
    {
        for (runtime::node* candidate : parent.children())
        {
            if (!candidate->is_destroy_pending() && candidate->name().view() == name && occurrence-- == 0)
            {
                return *candidate;
            }
        }
        FAIL("no node '" << std::string{name} << "'");
        throw;
    }

#if ALPHA_WITH_SCRIPTING
    // The number the script property @p name holds; NaN when it holds none.
    float number_property(const runtime::lua_behavior& script, std::string_view name)
    {
        const std::optional<runtime::field_value> value = script.property(name);
        const float* number = value.has_value() ? std::get_if<float>(&*value) : nullptr;
        return number != nullptr ? *number : std::numeric_limits<float>::quiet_NaN();
    }
#endif

    runtime::save_document capture(engine_fixture& fixture)
    {
        std::string error;
        std::optional<runtime::save_document> save = fixture.saves().capture(&error);
        REQUIRE_MESSAGE(save.has_value(), error);
        return *save;
    }

    json scene_entry(const runtime::save_document& save)
    {
        const json document = json::parse(save.to_string());
        REQUIRE(document["scenes"].size() == 1);
        return document["scenes"][0];
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<save_test_counter>("save_test_counter")
        .field("count", &save_test_counter::count)
        .field("label", &save_test_counter::label)
        .saved();
    registry.register_component<save_test_unsaved>("save_test_unsaved").field("value", &save_test_unsaved::value);
}

TEST_CASE("save games: an unchanged level saves as no difference, and a change only as what changed")
{
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& scene = fixture.load_level(level);

    std::vector<std::string> marked;
    for (const runtime::scene::level_node& entry : scene.level_nodes())
    {
        if (entry.marked)
        {
            marked.push_back(entry.key);
        }
    }
    CHECK(marked == std::vector<std::string>{"crate", "front_door", "coins/coin", "coins/coin#1"});
    CHECK(scene.level_nodes().size() == 6);
    const json unchanged = scene_entry(capture(fixture));
    CHECK(unchanged["level"]["path"] == core::os::path_to_utf8(level));
    CHECK(unchanged["nodes"].empty());
    CHECK(unchanged["removed"].empty());
    CHECK(unchanged["spawned"].empty());

    runtime::node& crate = child(scene.root, "crate");
    crate.transform.set_position(core::math::vec3{2.0f, 0.0f, 0.0f});
    crate.get_component<save_test_counter>()->label = "steel";
    crate.get_component<save_test_unsaved>()->value = 99;
    // Neither the door's pose (it saves none) nor an unmarked node is saved.
    child(scene.root, "door").transform.set_position(core::math::vec3{5.0f, 5.0f, 5.0f});
    child(scene.root, "scenery").transform.set_position(core::math::vec3{0.0f, 0.0f, 0.0f});

    const json changed = scene_entry(capture(fixture));
    REQUIRE(changed["nodes"].size() == 1);
    const json& entry = changed["nodes"][0];
    CHECK(entry["key"] == "crate");
    CHECK(entry["position"] == json::array({2.0, 0.0, 0.0}));
    CHECK_FALSE(entry.contains("rotation"));
    CHECK_FALSE(entry.contains("scale"));
    CHECK_FALSE(entry.contains("active"));
    REQUIRE(entry["objects"].size() == 1);
    CHECK(entry["objects"][0]["name"] == "save_test_counter");
    CHECK(entry["objects"][0]["fields"] == json{{"label", "steel"}});
}

TEST_CASE("save games: a save restores poses, flags, fields, removed and spawned nodes over a fresh level")
{
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& scene = fixture.load_level(level);

    runtime::node& crate = child(scene.root, "crate");
    crate.transform.set_position(core::math::vec3{3.0f, 2.0f, 1.0f});
    crate.get_component<save_test_counter>()->count = 42;
    crate.get_component<save_test_unsaved>()->value = 99;
    child(scene.root, "door").set_active(false);
    scene.destroy_node(child(child(scene.root, "coins"), "coin", 1));
    runtime::node& spawned = scene.create_node("barrel", &crate);
    spawned.transform.set_position(core::math::vec3{0.0f, 0.0f, 7.0f});
    spawned.add_component(runtime::save_component{});
    spawned.add_component(save_test_counter{.count = 3, .label = "oil"});
    child(scene.root, "scenery").transform.set_position(core::math::vec3{0.0f, 0.0f, 0.0f});
    fixture.frame();

    const std::string text = capture(fixture).to_string();
    const std::optional<runtime::save_document> save = runtime::save_document::parse(text);
    REQUIRE(save.has_value());
    CHECK(save->levels() == std::vector<std::string>{core::os::path_to_utf8(level)});

    std::string error;
    REQUIRE(fixture.saves().restore(*save, &error));
    runtime::scene* restored = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(restored != nullptr);
    CHECK(&fixture.engine.scenes->active_scene() == restored);

    runtime::node& crate_again = child(restored->root, "crate");
    CHECK(crate_again.transform.get_position().x == 3.0f);
    CHECK(crate_again.transform.get_position().y == 2.0f);
    CHECK(crate_again.get_component<save_test_counter>()->count == 42);
    CHECK(crate_again.get_component<save_test_counter>()->label == "wood");
    // Not saved: back as the level has it.
    CHECK(crate_again.get_component<save_test_unsaved>()->value == 5);
    CHECK(child(restored->root, "scenery").transform.get_position().x == 9.0f);
    CHECK_FALSE(child(restored->root, "door").is_active());
    runtime::node& coins = child(restored->root, "coins");
    CHECK(coins.children().size() == 1);
    CHECK(child(coins, "coin").transform.get_position().z == 1.0f);
    runtime::node& barrel = child(crate_again, "barrel");
    CHECK(barrel.transform.get_position().z == 7.0f);
    CHECK(barrel.get_component<save_test_counter>()->count == 3);
    REQUIRE(barrel.get_component<runtime::save_component>() != nullptr);
    // Rebuilt from the save, not given by the level: a save made now
    // writes it as spawned again, and the coin as removed again.
    CHECK(barrel.get_component<runtime::save_component>()->level == nullptr);
    const json again = scene_entry(capture(fixture));
    CHECK(again["spawned"].size() == 1);
    CHECK(again["removed"] == json::array({"coins/coin#1"}));
}

TEST_CASE("save games: while a copy of an edited level plays, a save holds the copy and loads in its place")
{
    engine_fixture fixture;
    runtime::scene_manager& scenes = *fixture.engine.scenes;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& edited = fixture.load_level(level);
    // A tool's own scene, and an edit of the level not saved to its file.
    runtime::scene& tool = scenes.load(core::string_id{"editor"}, runtime::load_mode::additive);
    tool.create_node("editor camera");
    child(edited.root, "scenery").transform.set_position(core::math::vec3{4.0f, 4.0f, 4.0f});

    // Play as an editor starts it: the edited level and the tool's scene are
    // tool scenes, and a copy of the level as it stands plays.
    const runtime::scene_document snapshot = runtime::save_scene(edited);
    scenes.set_enabled(edited, false);
    scenes.set_tool_scene(edited, true);
    scenes.set_tool_scene(tool, true);
    runtime::scene& copy = scenes.load(core::string_id{"level (playing)"}, runtime::load_mode::additive);
    copy.set_source_path(edited.source_path());
    runtime::instantiate(snapshot, copy.root);
    runtime::mark_save_baseline(copy);
    scenes.set_active_scene(copy);

    runtime::node& crate = child(copy.root, "crate");
    crate.transform.set_position(core::math::vec3{3.0f, 2.0f, 1.0f});
    crate.get_component<save_test_counter>()->count = 42;
    copy.destroy_node(child(child(copy.root, "coins"), "coin", 1));
    runtime::node& barrel = copy.create_node("barrel");
    barrel.add_component(runtime::save_component{});
    fixture.frame();

    // The save holds the copy, against the level as play started it, and
    // not the edited level.
    const runtime::save_document save = capture(fixture);
    const json entry = scene_entry(save);
    CHECK(entry["level"]["path"] == core::os::path_to_utf8(level));
    CHECK(entry["active"] == true);
    REQUIRE(entry["nodes"].size() == 1);
    CHECK(entry["nodes"][0]["key"] == "crate");
    CHECK(entry["removed"] == json::array({"coins/coin#1"}));
    CHECK(entry["spawned"].size() == 1);

    // Play goes on past the save, then loads it.
    crate.transform.set_position(core::math::vec3{8.0f, 8.0f, 8.0f});
    fixture.frame();
    std::string error;
    REQUIRE_MESSAGE(fixture.saves().restore(save, &error), error);

    // The level loaded as a scene of the game in the copy's place.
    CHECK(scenes.find(core::string_id{"level (playing)"}) == nullptr);
    runtime::scene* restored = scenes.find(core::string_id{"level"});
    REQUIRE(restored != nullptr);
    CHECK(restored != &edited);
    CHECK_FALSE(scenes.is_tool_scene(*restored));
    CHECK(&scenes.active_scene() == restored);
    runtime::node& crate_again = child(restored->root, "crate");
    CHECK(crate_again.transform.get_position().x == 3.0f);
    CHECK(crate_again.get_component<save_test_counter>()->count == 42);
    CHECK(child(restored->root, "coins").children().size() == 1);
    CHECK(child(restored->root, "barrel").get_component<runtime::save_component>() != nullptr);

    // The edited level and the tool's scene stay as they were.
    REQUIRE(scenes.scene_count() == 4);
    CHECK(&scenes.scene_at(1) == &edited);
    CHECK(&scenes.scene_at(2) == &tool);
    CHECK(&scenes.scene_at(3) == restored);
    CHECK(scenes.is_tool_scene(edited));
    CHECK_FALSE(scenes.is_enabled(edited));
    runtime::node& edited_crate = child(edited.root, "crate");
    CHECK(edited_crate.transform.get_position().x == 1.0f);
    CHECK(edited_crate.get_component<save_test_counter>()->count == 1);
    CHECK(child(edited.root, "coins").children().size() == 2);
    CHECK(child(edited.root, "scenery").transform.get_position().x == 4.0f);
    CHECK(tool.root.children().size() == 1);

    // Stop as an editor does: the game's scenes go, and the edited level is
    // the game's again.
    scenes.unload(*restored);
    scenes.set_tool_scene(edited, false);
    scenes.set_tool_scene(tool, false);
    scenes.set_enabled(edited, true);
    scenes.set_active_scene(edited);
    CHECK(scenes.scene_count() == 3);
    CHECK(scenes.find(core::string_id{"level"}) == &edited);
    CHECK(child(edited.root, "crate").transform.get_position().x == 1.0f);
}

TEST_CASE("save games: a section's data comes back with the game version it was saved with")
{
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    fixture.load_level(level);

    std::string inventory = "sword";
    std::string read_back;
    std::int64_t read_version = 0;
    fixture.saves().set_section(
        "inventory",
        [&inventory] { return inventory; },
        [&read_back, &read_version](std::string_view data, std::int64_t version)
        {
            read_back = std::string{data};
            read_version = version;
        });
    fixture.saves().set_game_version(1);
    const runtime::save_document old_save = capture(fixture);
    CHECK(old_save.game_version() == 1);
    CHECK(old_save.section("inventory") == "sword");

    // A newer game migrates what an older one wrote.
    fixture.saves().set_game_version(2);
    REQUIRE(fixture.saves().restore(old_save));
    CHECK(read_back == "sword");
    CHECK(read_version == 1);
    CHECK(fixture.saves().remove_section("inventory"));
    CHECK_FALSE(fixture.saves().remove_section("inventory"));
}

TEST_CASE("save games: a save of a newer format, or no save at all, is refused")
{
    std::string error;
    CHECK_FALSE(runtime::save_document::parse("not json", &error).has_value());
    CHECK_FALSE(error.empty());
    CHECK_FALSE(runtime::save_document::parse(R"({"format": "alphaengine.scene", "version": 1, "scenes": []})", &error)
                    .has_value());
    CHECK_FALSE(runtime::save_document::parse(R"({"format": "alphaengine.save", "version": 99, "scenes": []})", &error)
                    .has_value());
    CHECK(error.find("newer") != std::string::npos);
    const std::optional<runtime::save_document> minimal =
        runtime::save_document::parse(R"({"format": "alphaengine.save", "version": 1, "scenes": []})");
    REQUIRE(minimal.has_value());
    CHECK(minimal->source_version() == 1);
    CHECK(minimal->game_version() == 1);
}

TEST_CASE("save games: a slot is written on the I/O thread, listed, loaded and removed")
{
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& scene = fixture.load_level(level);
    child(scene.root, "crate").get_component<save_test_counter>()->count = 17;

    std::vector<runtime::save_finished> results;
    const auto record = [&results](const runtime::save_finished& result) { results.push_back(result); };
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(fixture.saves().save("bad/slot"));
    }
    REQUIRE(fixture.saves().save("slot_1", record));
    // A load asked for right after reads what the save wrote.
    REQUIRE(fixture.saves().load("slot_1", record));
    CHECK(fixture.saves().busy());
    fixture.saves().flush();
    CHECK_FALSE(fixture.saves().busy());

    REQUIRE(results.size() == 2);
    CHECK(results[0].operation == runtime::save_operation::save);
    CHECK(results[0].ok);
    CHECK(results[1].operation == runtime::save_operation::load);
    CHECK(results[1].ok);
    CHECK(fixture.saves().exists("slot_1"));
    CHECK_FALSE(std::filesystem::exists(fixture.saves().slot_path("slot_1").string() + ".tmp"));
    CHECK(fixture.saves().slots() == std::vector<std::string>{"slot_1"});
    runtime::scene* restored = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(restored != nullptr);
    CHECK(child(restored->root, "crate").get_component<save_test_counter>()->count == 17);

    CHECK(fixture.saves().remove("slot_1"));
    CHECK_FALSE(fixture.saves().exists("slot_1"));
    CHECK(fixture.saves().slots().empty());
}

TEST_CASE("save games: loading a missing or corrupt slot fails and leaves the scenes as they are")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& scene = fixture.load_level(level);
    runtime::node& crate = child(scene.root, "crate");
    crate.get_component<save_test_counter>()->count = 8;

    std::vector<runtime::save_finished> results;
    const auto record = [&results](const runtime::save_finished& result) { results.push_back(result); };
    REQUIRE(fixture.saves().load("missing", record));
    fixture.saves().flush();
    std::filesystem::create_directories(fixture.saves().directory());
    fixture.directory.write_file("saves/corrupt.save.json", "{\"format\": \"alphaengine.save\", \"vers");
    REQUIRE(fixture.saves().load("corrupt", record));
    fixture.saves().flush();

    REQUIRE(results.size() == 2);
    CHECK_FALSE(results[0].ok);
    CHECK(results[0].error.find("missing") != std::string::npos);
    CHECK_FALSE(results[1].ok);
    CHECK(results[1].error.find("corrupt") != std::string::npos);
    CHECK(fixture.engine.scenes->find(core::string_id{"level"}) == &scene);
    CHECK(crate.get_component<save_test_counter>()->count == 8);
}

TEST_CASE("save games: a slot whose values have the wrong types is refused before the level is touched")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& scene = fixture.load_level(level);
    child(scene.root, "crate").get_component<save_test_counter>()->count = 8;
    json valid = json::parse(capture(fixture).to_string());
    valid["scenes"][0]["nodes"] = json::array({json{{"key", "crate"}, {"position", {1, 2, 3}}}});
    valid["scenes"][0]["spawned"] =
        json::array({json{{"parent", nullptr}, {"document", json::parse(runtime::scene_document{}.to_string())}}});
    REQUIRE(runtime::save_document::parse(valid.dump()).has_value());

    std::vector<json> broken;
    broken.push_back(valid);
    broken.back()["scenes"][0]["level"]["guid"] = 5;
    broken.push_back(valid);
    broken.back()["scenes"][0]["active"] = "yes";
    broken.push_back(valid);
    broken.back()["scenes"][0]["spawned"][0]["states"] = json::array({7});
    broken.push_back(valid);
    broken.back()["scenes"][0]["nodes"][0]["position"] = json::array({1, "two", 3});
    broken.push_back(valid);
    broken.back()["scenes"][0]["nodes"][0]["objects"] = json::array({json{{"name", 3}}});
    broken.push_back(valid);
    broken.back()["scenes"][0]["removed"] = json::array({json::object()});
    broken.push_back(valid);
    broken.back()["data"] = json{{"inventory", 12}};
    broken.push_back(valid);
    broken.back()["game_version"] = "2";
    broken.push_back(valid);
    broken.back()["scenes"][0]["level"] = "level.scene.json";

    std::filesystem::create_directories(fixture.saves().directory());
    std::vector<runtime::save_finished> results;
    for (std::size_t i = 0; i < broken.size(); ++i)
    {
        CAPTURE(i);
        std::string error;
        CHECK_FALSE(runtime::save_document::parse(broken[i].dump(), &error).has_value());
        CHECK_FALSE(error.empty());
        const std::string slot = "broken_" + std::to_string(i);
        fixture.directory.write_file("saves/" + slot + ".save.json", broken[i].dump());
        REQUIRE(fixture.saves().load(slot,
                                     [&results](const runtime::save_finished& result) { results.push_back(result); }));
        fixture.saves().flush();
    }
    REQUIRE(results.size() == broken.size());
    for (const runtime::save_finished& result : results)
    {
        CHECK_FALSE(result.ok);
    }
    CHECK(&fixture.level() == &scene);
    CHECK(child(scene.root, "crate").get_component<save_test_counter>()->count == 8);

    // A key with an occurrence past any number resolves to no node.
    json far = valid;
    far["scenes"][0]["nodes"][0]["key"] = "coins/coin#99999999999999999999";
    const std::optional<runtime::save_document> far_save = runtime::save_document::parse(far.dump());
    REQUIRE(far_save.has_value());
    CHECK(fixture.saves().restore(*far_save));
}

TEST_CASE("save games: a level node marked at run time is saved once and marked again, never duplicated")
{
    engine_fixture fixture;
    const std::filesystem::path level = fixture.directory.write_file("level.scene.json", k_level);
    runtime::scene& scene = fixture.load_level(level);
    runtime::node& scenery = child(scene.root, "scenery");
    scenery.add_component(runtime::save_component{});
    scenery.transform.set_position(core::math::vec3{1.0f, 1.0f, 1.0f});

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        CAPTURE(cycle);
        const runtime::save_document save = capture(fixture);
        const json entry = scene_entry(save);
        CHECK(entry["spawned"].empty());
        REQUIRE(entry["nodes"].size() == 1);
        CHECK(entry["nodes"][0]["key"] == "scenery");
        CHECK(entry["nodes"][0].contains("marker"));
        REQUIRE(fixture.saves().restore(save));
        runtime::scene& restored = fixture.level();
        std::size_t sceneries = 0;
        for (runtime::node* top : restored.root.children())
        {
            sceneries += top->name().view() == "scenery" ? 1 : 0;
        }
        CHECK(sceneries == 1);
        runtime::node& again = child(restored.root, "scenery");
        CHECK(again.has_component<runtime::save_component>());
        CHECK(again.transform.get_position().x == 1.0f);
    }
}

TEST_CASE("save games: nodes that would share a save key are told apart, and each one's removal is kept")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    engine_fixture fixture;
    json level = json::parse(k_level);
    for (int id = 7; id <= 8; ++id)
    {
        level["nodes"].push_back(
            json{{"id", id},
                 {"name", "door/" + std::to_string(id)},
                 {"parent", nullptr},
                 {"active", true},
                 {"transform", {{"position", {0, 0, id}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
                 {"components", json::array({json{{"type", "save"}, {"fields", {{"id", "twin"}}}}})}});
    }
    const std::filesystem::path path = fixture.directory.write_file("level.scene.json", level.dump());
    runtime::scene& scene = fixture.load_level(path);
    std::vector<std::string> keys;
    for (const runtime::scene::level_node& entry : scene.level_nodes())
    {
        keys.push_back(entry.key);
    }
    CHECK(std::find(keys.begin(), keys.end(), "twin") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "twin@1") != keys.end());
    // A name's own '/' and '#' are escaped in a generated key.
    CHECK(runtime::save_key_of(scene.create_node("a/b#c")) == "a\\/b\\#c");

    scene.destroy_node(child(scene.root, "door/8"));
    child(scene.root, "door/7").transform.set_position(core::math::vec3{5.0f, 0.0f, 0.0f});
    fixture.frame();
    const runtime::save_document save = capture(fixture);
    CHECK(scene_entry(save)["removed"] == json::array({"twin@1"}));
    REQUIRE(fixture.saves().restore(save));
    runtime::scene& restored = fixture.level();
    CHECK(child(restored.root, "door/7").transform.get_position().x == 5.0f);
    for (runtime::node* top : restored.root.children())
    {
        CHECK(top->name().view() != "door/8");
    }
}

TEST_CASE("save games: a slot name Windows reserves for a device is not a slot")
{
    CHECK(runtime::save_games::valid_slot("slot_1"));
    CHECK(runtime::save_games::valid_slot("console"));
    for (const char* reserved : {"con", "NUL", "Aux", "prn", "com1", "LPT9"})
    {
        CAPTURE(reserved);
        CHECK_FALSE(runtime::save_games::valid_slot(reserved));
    }
}

#if ALPHA_WITH_SCRIPTING
TEST_CASE("save games: a script's on_save state comes back to its on_load after its start, migrated by version")
{
    engine_fixture fixture;
    const std::filesystem::path script = fixture.directory.write_file("tally.lua", R"(
local tally = { properties = { restored = -1, version_seen = 0 } }

function tally:on_start()
    self.count = 0
end

function tally:on_update(dt)
    self.count = self.count + 1
end

function tally:on_save()
    return { count = self.count, at = vec3(1, 2, 3), tags = { "a", "b" } }
end

function tally:on_load(state, version)
    self.version_seen = version
    if version < 2 then
        self.restored = state.points
    else
        self.restored = state.count
    end
    assert(state.at == nil or (state.at.y == 2 and state.tags[2] == "b"))
end

return tally
)");
    json level = json::parse(k_level);
    level["nodes"].push_back(json{
        {"id", 7},
        {"name", "tally"},
        {"parent", nullptr},
        {"active", true},
        {"transform", {{"position", {0, 0, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
        {"components",
         json::array({json{{"type", "save"}, {"fields", json::object()}},
                      json{{"type", "lua_behavior"}, {"fields", {{"script", core::os::path_to_utf8(script)}}}}})}});
    const std::filesystem::path level_path = fixture.directory.write_file("level.scene.json", level.dump());
    fixture.load_level(level_path);
    for (int i = 0; i < 3; ++i)
    {
        fixture.frame();
    }

    fixture.saves().set_game_version(2);
    const runtime::save_document save = capture(fixture);
    const json entry = scene_entry(save);
    REQUIRE(entry["nodes"].size() == 1);
    const json& state = entry["nodes"][0]["objects"][0]["state"];
    CHECK(state["at"] == json{{"$vec3", json::array({1.0, 2.0, 3.0})}});
    const std::int64_t saved_count = state["count"].get<std::int64_t>();
    CHECK(saved_count > 0);

    const auto restored_tally = [&fixture]() -> runtime::lua_behavior&
    {
        runtime::scene* scene = fixture.engine.scenes->find(core::string_id{"level"});
        REQUIRE(scene != nullptr);
        auto* script_behavior = child(scene->root, "tally").get_component<runtime::behavior_component>();
        REQUIRE(script_behavior != nullptr);
        auto* found = script_behavior->get_as<runtime::lua_behavior>();
        REQUIRE(found != nullptr);
        return *found;
    };

    REQUIRE(fixture.saves().restore(save));
    // Held until the script has started.
    CHECK(number_property(restored_tally(), "restored") == -1.0f);
    fixture.frame();
    CHECK(number_property(restored_tally(), "restored") == static_cast<float>(saved_count));
    CHECK(number_property(restored_tally(), "version_seen") == 2.0f);

    // A save of the game's first version held the count as "points".
    json old_save = json::parse(save.to_string());
    old_save["game_version"] = 1;
    old_save["scenes"][0]["nodes"][0]["objects"][0]["state"] = json{{"points", 7}};
    const std::optional<runtime::save_document> older = runtime::save_document::parse(old_save.dump());
    REQUIRE(older.has_value());
    REQUIRE(fixture.saves().restore(*older));
    fixture.frame();
    CHECK(number_property(restored_tally(), "restored") == 7.0f);
    CHECK(number_property(restored_tally(), "version_seen") == 1.0f);
}
#endif

#if ALPHA_WITH_SCRIPTING
TEST_CASE("save games: a save taken before a restored script starts holds the properties it was restored with")
{
    engine_fixture fixture;
    const std::filesystem::path script = fixture.directory.write_file("props.lua", R"(
local props = { properties = { value = -1 } }

return props
)");
    json level = json::parse(k_level);
    level["nodes"].push_back(json{
        {"id", 7},
        {"name", "props"},
        {"parent", nullptr},
        {"active", true},
        {"transform", {{"position", {0, 0, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
        {"components",
         json::array({json{{"type", "save"}, {"fields", json::object()}},
                      json{{"type", "lua_behavior"}, {"fields", {{"script", core::os::path_to_utf8(script)}}}}})}});
    fixture.load_level(fixture.directory.write_file("level.scene.json", level.dump()));
    fixture.frame();
    const auto props = [&fixture]() -> runtime::lua_behavior&
    {
        auto* holder = child(fixture.level().root, "props").get_component<runtime::behavior_component>();
        REQUIRE(holder != nullptr);
        return *holder->get_as<runtime::lua_behavior>();
    };
    REQUIRE(props().set_property("value", 5.0f));
    const runtime::save_document save = capture(fixture);

    // Restored, then saved again before a frame has started the script.
    REQUIRE(fixture.saves().restore(save));
    const runtime::save_document again = capture(fixture);
    REQUIRE(fixture.saves().restore(again));
    fixture.frame();
    CHECK(number_property(props(), "value") == 5.0f);
}
#endif

#if ALPHA_WITH_SCRIPTING
TEST_CASE("save games: a save taken before a restored script starts holds the state it waits to take")
{
    engine_fixture fixture;
    const std::filesystem::path script = fixture.directory.write_file("keeper.lua", R"(
local keeper = { properties = { value = -1 } }

function keeper:on_start()
    self.value = 0
end

function keeper:on_save()
    return { value = self.value }
end

function keeper:on_load(state)
    self.value = state.value
end

return keeper
)");
    json level = json::parse(k_level);
    level["nodes"].push_back(json{
        {"id", 7},
        {"name", "keeper"},
        {"parent", nullptr},
        {"active", true},
        {"transform", {{"position", {0, 0, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
        {"components",
         json::array({json{{"type", "save"}, {"fields", json::object()}},
                      json{{"type", "lua_behavior"}, {"fields", {{"script", core::os::path_to_utf8(script)}}}}})}});
    fixture.load_level(fixture.directory.write_file("level.scene.json", level.dump()));
    fixture.frame();
    fixture.saves().set_game_version(1);
    json written = json::parse(capture(fixture).to_string());
    written["scenes"][0]["nodes"][0]["objects"][0]["state"] = json{{"value", 9}};
    const std::optional<runtime::save_document> save = runtime::save_document::parse(written.dump());
    REQUIRE(save.has_value());

    // Saved again before a frame has started the script, twice: the state it waits for, not a fresh start's.
    fixture.saves().set_game_version(2);
    REQUIRE(fixture.saves().restore(*save));
    for (int round = 0; round < 2; ++round)
    {
        const runtime::save_document again = capture(fixture);
        const json object = scene_entry(again)["nodes"][0]["objects"][0];
        CHECK(object["state"] == json{{"value", 9}});
        CHECK(object["game_version"] == 1);
        REQUIRE(fixture.saves().restore(again));
    }
    fixture.frame();
    runtime::scene* scene = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(scene != nullptr);
    auto* holder = child(scene->root, "keeper").get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    CHECK(number_property(*holder->get_as<runtime::lua_behavior>(), "value") == 9.0f);
}
#endif

#if ALPHA_WITH_SCRIPTING
namespace
{
    constexpr const char* k_counter_script = R"(
local counter = { properties = { hits = 0, restored = -1 } }

function counter:on_start()
    self.hits = 0
end

function counter:on_save()
    return { bag = { [101] = 3, [7] = "x" }, sparse = { 1, nil, 3 }, dollar = { ["$vec3"] = 1 } }
end

function counter:on_load(state)
    self.restored = state.bag[101] + (state.bag[7] == "x" and 10 or 0) + state.sparse[3] + state.dollar["$vec3"]
end

return counter
)";

    constexpr const char* k_other_script = R"(
local other = { properties = { restored = -1 } }

function other:on_save()
    return { who = "other" }
end

function other:on_load(state)
    self.restored = state.who == "other" and 1 or 0
end

return other
)";

    // The level with a marked node "multi" running @p scripts, written to @p fixture's directory.
    std::filesystem::path script_level(engine_fixture& fixture, const std::vector<std::filesystem::path>& scripts)
    {
        json components = json::array({json{{"type", "save"}, {"fields", json::object()}}});
        for (const std::filesystem::path& script : scripts)
        {
            components.push_back(
                json{{"type", "lua_behavior"}, {"fields", {{"script", core::os::path_to_utf8(script)}}}});
        }
        json level = json::parse(k_level);
        level["nodes"].push_back(
            json{{"id", 7},
                 {"name", "multi"},
                 {"parent", nullptr},
                 {"active", true},
                 {"transform", {{"position", {0, 0, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
                 {"components", components}});
        return fixture.directory.write_file("level.scene.json", level.dump());
    }

    std::vector<runtime::lua_behavior*> scripts_of(runtime::node& owner)
    {
        std::vector<runtime::lua_behavior*> scripts;
        if (const auto* holder = owner.get_component<runtime::behavior_component>())
        {
            for (std::size_t i = 0; i < holder->size(); ++i)
            {
                if (auto* script = dynamic_cast<runtime::lua_behavior*>(holder->at(i)))
                {
                    scripts.push_back(script);
                }
            }
        }
        return scripts;
    }
} // namespace

TEST_CASE("save games: a script's restored properties outlast its on_start, and odd tables survive the round trip")
{
    engine_fixture fixture;
    const std::filesystem::path counter = fixture.directory.write_file("counter.lua", k_counter_script);
    fixture.load_level(script_level(fixture, {counter}));
    fixture.frame();
    runtime::lua_behavior* script = scripts_of(child(fixture.level().root, "multi")).at(0);
    REQUIRE(script->set_property("hits", runtime::field_value{5.0f}));

    const runtime::save_document save = capture(fixture);
    REQUIRE(fixture.saves().restore(save));
    runtime::lua_behavior* again = scripts_of(child(fixture.level().root, "multi")).at(0);
    fixture.frame();
    CHECK(number_property(*again, "hits") == 5.0f);
    CHECK(number_property(*again, "restored") == 17.0f);
}

TEST_CASE("save games: scripts added and removed at run time are added and removed again, each with its own state")
{
    engine_fixture fixture;
    const std::filesystem::path counter = fixture.directory.write_file("counter.lua", k_counter_script);
    const std::filesystem::path other = fixture.directory.write_file("other.lua", k_other_script);
    fixture.load_level(script_level(fixture, {counter, other}));
    fixture.frame();

    // The first script goes; one of another script comes on another node.
    runtime::node& multi = child(fixture.level().root, "multi");
    multi.get_component<runtime::behavior_component>()->remove(0);
    REQUIRE(runtime::add_behavior<runtime::lua_behavior>(child(fixture.level().root, "crate"),
                                                         *fixture.engine.scripts,
                                                         core::os::path_to_utf8(other)) != nullptr);
    fixture.frame();

    const runtime::save_document save = capture(fixture);
    REQUIRE(fixture.saves().restore(save));
    fixture.frame();
    const std::vector<runtime::lua_behavior*> on_multi = scripts_of(child(fixture.level().root, "multi"));
    REQUIRE(on_multi.size() == 1);
    // A script's path is kept in the VFS's generic form, '/'-separated on every platform.
    const std::u8string generic = other.lexically_normal().generic_u8string();
    CHECK(on_multi[0]->script() == std::string(generic.begin(), generic.end()));
    CHECK(number_property(*on_multi[0], "restored") == 1.0f);
    const std::vector<runtime::lua_behavior*> on_crate = scripts_of(child(fixture.level().root, "crate"));
    REQUIRE(on_crate.size() == 1);
    CHECK(number_property(*on_crate[0], "restored") == 1.0f);
}

TEST_CASE("save games: a save whose script state has no data form fails with the reason and writes nothing")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    engine_fixture fixture;
    const std::filesystem::path bad = fixture.directory.write_file("bad.lua", R"(
local bad = {}

function bad:on_save()
    local made = self.node:scene():create_node("made in on_save")
    return { call = function() end, made = made ~= nil }
end

return bad
)");
    fixture.load_level(script_level(fixture, {bad}));
    fixture.frame();

    std::string error;
    CHECK_FALSE(fixture.saves().capture(&error).has_value());
    CHECK(error.find("on_save") != std::string::npos);
    std::vector<runtime::save_finished> results;
    REQUIRE(fixture.saves().save("slot_1",
                                 [&results](const runtime::save_finished& result) { results.push_back(result); }));
    fixture.saves().flush();
    REQUIRE(results.size() == 1);
    CHECK_FALSE(results[0].ok);
    CHECK_FALSE(results[0].error.empty());
    CHECK_FALSE(fixture.saves().exists("slot_1"));
}
#endif
