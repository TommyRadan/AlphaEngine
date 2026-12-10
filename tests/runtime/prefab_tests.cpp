// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A component with a few fields of the kinds an override carries.
    struct prefab_part
    {
        float speed{1.0f};
        std::string label;
        std::string texture;
    };

    // A component no prefab node has, for an instance to gain.
    struct prefab_extra
    {
        int count{0};
    };

    // A scene of its own, quit when the test is done.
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

    // Writes the crate prefab — a root with one child lamp — to @p path.
    void write_crate_prefab(const std::filesystem::path& path,
                            float root_speed,
                            const std::string& root_label,
                            const std::string& lamp_label)
    {
        scene_fixture builder;
        runtime::node& root = builder.scene.create_node("crate");
        root.add_component(prefab_part{.speed = root_speed, .label = root_label});
        runtime::node& lamp = builder.scene.create_node("lamp", &root);
        lamp.transform.set_position(core::math::vec3{0.0f, 0.0f, 1.0f});
        lamp.add_component(prefab_part{.speed = 2.0f, .label = lamp_label});
        REQUIRE(runtime::save_subtree(root).write(path));
    }

    const prefab_part& part_of(runtime::node& node)
    {
        const auto* part = node.get_component<prefab_part>();
        REQUIRE(part != nullptr);
        return *part;
    }

    runtime::node& child_named(runtime::node& parent, const char* name)
    {
        for (runtime::node* child : parent.children())
        {
            if (child->name() == core::string_id{name})
            {
                return *child;
            }
        }
        FAIL("no child named " << name);
        return parent;
    }

    // The saved scene @p scene as JSON.
    nlohmann::json saved(runtime::scene& scene)
    {
        return nlohmann::json::parse(runtime::save_scene(scene).to_string());
    }

    // Loads the document @p text into a fresh scene of @p fixture.
    void load_into(scene_fixture& fixture, const std::string& text)
    {
        const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text);
        REQUIRE(document.has_value());
        runtime::instantiate(*document, fixture.scene.root);
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<prefab_part>("test_prefab_part")
        .field("speed", &prefab_part::speed)
        .field("label", &prefab_part::label)
        .field("texture", &prefab_part::texture)
        .asset("texture");
    registry.register_component<prefab_extra>("test_prefab_extra").field("count", &prefab_extra::count);
}

TEST_CASE("prefab: an instance saves as its prefab plus the properties it overrides")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "crate.prefab.json";
    write_crate_prefab(prefab, 1.0f, "wood", "bulb");
    const std::string reference = core::os::path_to_utf8(prefab);

    scene_fixture level;
    runtime::node* first = runtime::instantiate_prefab(reference, level.scene.root);
    runtime::node* second = runtime::instantiate_prefab(reference, level.scene.root);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    CHECK(first->name() == core::string_id{"crate"});
    CHECK(part_of(*first).label == "wood");
    CHECK(part_of(child_named(*first, "lamp")).label == "bulb");
    REQUIRE(first->get_component<runtime::prefab_instance_component>() != nullptr);
    CHECK(first->get_component<runtime::prefab_instance_component>()->reference == reference);
    CHECK(first->get_component<runtime::prefab_node_component>()->id == 1);
    CHECK(child_named(*first, "lamp").get_component<runtime::prefab_node_component>()->id == 2);

    first->get_component<prefab_part>()->label = "painted";
    child_named(*first, "lamp").transform.set_position(core::math::vec3{0.0f, 0.5f, 2.0f});
    second->transform.set_position(core::math::vec3{3.0f, 0.0f, 0.0f});
    second->set_name("crate (2)");

    const nlohmann::json json = saved(level.scene);
    CHECK(json["version"] == 4);
    REQUIRE(json["nodes"].size() == 2);
    const nlohmann::json& a = json["nodes"][0];
    CHECK(a["prefab"] == reference);
    CHECK_FALSE(a.contains("components"));
    CHECK(a["overrides"] == nlohmann::json::parse(R"([
        {"node": [1], "property": "test_prefab_part.label", "value": "painted"},
        {"node": [2], "property": "transform.position", "value": [0.0, 0.5, 2.0]}
    ])"));
    // The root's own name and pose are the instance's, not overrides.
    const nlohmann::json& b = json["nodes"][1];
    CHECK(b["name"] == "crate (2)");
    CHECK(b["transform"]["position"] == nlohmann::json::array({3.0, 0.0, 0.0}));
    CHECK(b["overrides"] == nlohmann::json::array());
}

TEST_CASE("prefab: editing a prefab updates its instances' properties they do not override when loaded again")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "crate.prefab.json";
    write_crate_prefab(prefab, 1.0f, "wood", "bulb");
    const std::string reference = core::os::path_to_utf8(prefab);

    std::string scene_text;
    {
        scene_fixture level;
        runtime::node* first = runtime::instantiate_prefab(reference, level.scene.root);
        runtime::node* second = runtime::instantiate_prefab(reference, level.scene.root);
        REQUIRE(first != nullptr);
        REQUIRE(second != nullptr);
        first->get_component<prefab_part>()->label = "painted";
        child_named(*first, "lamp").transform.set_position(core::math::vec3{0.0f, 0.5f, 2.0f});
        second->transform.set_position(core::math::vec3{3.0f, 0.0f, 0.0f});
        scene_text = runtime::save_scene(level.scene).to_string();
    }

    // The prefab changes: the root's speed and label and the lamp's label.
    write_crate_prefab(prefab, 5.0f, "oak", "led");

    scene_fixture reloaded;
    load_into(reloaded, scene_text);
    REQUIRE(reloaded.scene.root.children().size() == 2);
    runtime::node& first = *reloaded.scene.root.children()[0];
    runtime::node& second = *reloaded.scene.root.children()[1];

    // Not overridden: the prefab's new values. Overridden: the instance's.
    CHECK(part_of(first).speed == 5.0f);
    CHECK(part_of(first).label == "painted");
    CHECK(part_of(child_named(first, "lamp")).label == "led");
    CHECK(child_named(first, "lamp").transform.get_position().y == 0.5f);
    CHECK(part_of(second).speed == 5.0f);
    CHECK(part_of(second).label == "oak");
    CHECK(part_of(child_named(second, "lamp")).label == "led");
    CHECK(child_named(second, "lamp").transform.get_position().z == 1.0f);
    CHECK(second.transform.get_position().x == 3.0f);

    // Saving again writes the same instances: the same overrides, nothing the prefab now says.
    CHECK(runtime::save_scene(reloaded.scene).to_string() == scene_text);
}

TEST_CASE("prefab: a prefab referenced by GUID loads after it was renamed")
{
    tests::temporary_directory directory;
    REQUIRE(core::default_vfs().mount_count() == 0);
    core::default_vfs().mount_directory(directory.path());
    write_crate_prefab(directory.path() / "prefabs/crate.prefab.json", 1.0f, "wood", "bulb");
    assets::asset_database database{directory.path()};
    const auto rescan = [&database]
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
    };
    rescan();
    const core::guid crate = database.guid_of("prefabs/crate.prefab.json").value();

    runtime::engine_services services;
    services.asset_database = &database;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    {
        runtime::scene& level = scenes.load("level", runtime::load_mode::additive);
        REQUIRE(runtime::instantiate_prefab(crate.to_string(), level.root) != nullptr);
        const nlohmann::json json = saved(level);
        CHECK(json["nodes"][0]["prefab"] ==
              nlohmann::json{{"guid", crate.to_string()}, {"path", "prefabs/crate.prefab.json"}});
        const std::string text = runtime::save_scene(level).to_string();
        scenes.unload(level);
        scenes.apply_deferred();

        std::filesystem::create_directories(directory.path() / "props");
        std::filesystem::rename(directory.path() / "prefabs/crate.prefab.json",
                                directory.path() / "props/wooden_crate.prefab.json");
        rescan();

        runtime::scene& again = scenes.load("level", runtime::load_mode::additive);
        const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text);
        REQUIRE(document.has_value());
        runtime::instantiate(*document, again.root);
        REQUIRE(again.root.children().size() == 1);
        CHECK(part_of(*again.root.children().front()).label == "wood");
        CHECK(again.root.children().front()->get_component<runtime::prefab_instance_component>()->reference ==
              "props/wooden_crate.prefab.json");
    }
    scenes.quit();
    core::default_vfs().unmount_all();
}

TEST_CASE("prefab: a node added under an instance's root is kept; what overrides cannot hold is not saved")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "crate.prefab.json";
    write_crate_prefab(prefab, 1.0f, "wood", "bulb");
    const std::string reference = core::os::path_to_utf8(prefab);

    std::string text;
    {
        scene_fixture level;
        runtime::node* instance = runtime::instantiate_prefab(reference, level.scene.root);
        REQUIRE(instance != nullptr);
        runtime::node& label = level.scene.create_node("price_tag", instance);
        label.add_component(prefab_part{.label = "sale"});
        // A component the prefab node does not have, and a node below a prefab node: neither is an override.
        instance->add_component(prefab_extra{.count = 3});
        level.scene.create_node("deep", &child_named(*instance, "lamp"));
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            text = runtime::save_scene(level.scene).to_string();
        }
        const nlohmann::json json = nlohmann::json::parse(text);
        REQUIRE(json["nodes"].size() == 2);
        CHECK(json["nodes"][0]["overrides"] == nlohmann::json::array());
        CHECK(json["nodes"][1]["name"] == "price_tag");
        CHECK(json["nodes"][1]["parent"] == json["nodes"][0]["id"]);
    }

    scene_fixture reloaded;
    load_into(reloaded, text);
    REQUIRE(reloaded.scene.root.children().size() == 1);
    runtime::node& instance = *reloaded.scene.root.children().front();
    CHECK(part_of(child_named(instance, "price_tag")).label == "sale");
    CHECK(child_named(instance, "price_tag").get_component<runtime::prefab_node_component>() == nullptr);
    CHECK(instance.get_component<prefab_extra>() == nullptr);
}

TEST_CASE("prefab: a clone of an instance is an instance of the same prefab")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "crate.prefab.json";
    write_crate_prefab(prefab, 1.0f, "wood", "bulb");
    scene_fixture level;
    runtime::node* instance = runtime::instantiate_prefab(core::os::path_to_utf8(prefab), level.scene.root);
    REQUIRE(instance != nullptr);
    instance->get_component<prefab_part>()->speed = 9.0f;
    level.scene.clone(*instance);

    const nlohmann::json json = saved(level.scene);
    REQUIRE(json["nodes"].size() == 2);
    for (const nlohmann::json& entry : json["nodes"])
    {
        CHECK(entry.contains("prefab"));
        CHECK(entry["overrides"] == nlohmann::json::parse(R"([
            {"node": [1], "property": "test_prefab_part.speed", "value": 9.0}
        ])"));
    }
}

namespace
{
    // Instantiates the prefab at @p reference under its node from its first update, as a script's hook would.
    struct prefab_spawner
    {
        std::string reference;
        runtime::node* spawned{nullptr};
        bool linked_at_once{false};

        void on_update(runtime::node& self)
        {
            if (spawned == nullptr)
            {
                spawned = runtime::instantiate_prefab(reference, self);
                linked_at_once = spawned != nullptr && spawned->parent() != nullptr;
            }
        }
    };
} // namespace

TEST_CASE("prefab: an instance made from inside a scene walk is linked, and its disabled nodes disabled, at the drain")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "crate.prefab.json";
    {
        scene_fixture builder;
        runtime::node& root = builder.scene.create_node("crate");
        root.add_component(prefab_part{.label = "wood"});
        runtime::node& lamp = builder.scene.create_node("lamp", &root);
        lamp.add_component(prefab_part{.label = "bulb"});
        lamp.set_active(false);
        REQUIRE(runtime::save_subtree(root).write(prefab));
    }

    scene_fixture level;
    runtime::node& spawner_node = level.scene.create_node("spawner");
    spawner_node.add_component(prefab_spawner{.reference = core::os::path_to_utf8(prefab)});
    level.scene.update();

    const auto* spawner = spawner_node.get_component<prefab_spawner>();
    REQUIRE(spawner != nullptr);
    REQUIRE(spawner->spawned != nullptr);
    runtime::node& instance = *spawner->spawned;
    CHECK_FALSE(spawner->linked_at_once);
    CHECK(part_of(instance).label == "wood");
    CHECK(instance.get_component<runtime::prefab_instance_component>() != nullptr);

    level.scene.apply_deferred();
    CHECK(instance.parent() == &spawner_node);
    runtime::node& lamp = child_named(instance, "lamp");
    CHECK(part_of(lamp).label == "bulb");
    CHECK_FALSE(lamp.is_active());
    CHECK(instance.is_active());
}

TEST_CASE("prefab: overrides a prefab no longer has, a missing prefab and a nested prefab are skipped")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "crate.prefab.json";
    write_crate_prefab(prefab, 1.0f, "wood", "bulb");
    const std::string reference = core::os::path_to_utf8(prefab);

    // A prefab that holds an instance of another.
    const std::filesystem::path outer = directory.path() / "stack.prefab.json";
    {
        nlohmann::json document = nlohmann::json::parse(R"({"format": "alphaengine.scene", "version": 3, "nodes": [
            {"id": 1, "name": "stack", "parent": null, "active": true,
             "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}, "components": []},
            {"id": 2, "parent": 1, "prefab": ""}]})");
        document["nodes"][1]["prefab"] = reference;
        directory.write_file("stack.prefab.json", document.dump());
    }

    nlohmann::json scene = nlohmann::json::parse(R"({"format": "alphaengine.scene", "version": 3, "nodes": [
        {"id": 1, "name": "kept", "parent": null, "prefab": "", "overrides": [
            {"node": [9], "property": "test_prefab_part.label", "value": "gone"},
            {"node": [1], "property": "test_prefab_part.missing_field_is_ignored_by_the_load", "value": 1},
            {"node": [1], "property": "test_prefab_extra.count", "value": 4},
            {"node": [2, 1], "property": "name", "value": "nested"},
            {"node": [1]},
            {"node": [2], "property": "name", "value": "renamed lamp"}]},
        {"id": 2, "name": "missing", "parent": null, "prefab": "nowhere.prefab.json"},
        {"id": 3, "name": "outer", "parent": null, "prefab": ""}]})");
    scene["nodes"][0]["prefab"] = reference;
    scene["nodes"][2]["prefab"] = core::os::path_to_utf8(outer);

    scene_fixture level;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        load_into(level, scene.dump());
    }
    // The good override applied, the rest skipped; the missing prefab built nothing; the outer prefab built
    // its own node but not the nested instance.
    REQUIRE(level.scene.root.children().size() == 2);
    runtime::node& kept = *level.scene.root.children()[0];
    CHECK(kept.name() == core::string_id{"kept"});
    CHECK(part_of(kept).label == "wood");
    CHECK(kept.get_component<prefab_extra>() == nullptr);
    CHECK(kept.children().front()->name() == core::string_id{"renamed lamp"});
    runtime::node& stacked = *level.scene.root.children()[1];
    CHECK(stacked.name() == core::string_id{"outer"});
    CHECK(stacked.children().empty());
}
