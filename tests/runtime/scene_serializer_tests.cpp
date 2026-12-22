// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/scene_objects.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <core/vfs/directory_mount.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/placeholder_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/lighting_bake.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    enum class mood : std::uint8_t
    {
        calm,
        curious,
        cross,
    };

    // A component with a field of most kinds, registered below the way a game module registers its own.
    struct tagged_component
    {
        float speed{1.0f};
        int count{0};
        bool enabled{true};
        std::string label;
        core::math::vec3 offset{0.0f, 0.0f, 0.0f};
        mood feeling{mood::calm};
    };

    // A component built and configured by a factory and a setter that take the loading scene's services; each
    // records the services it was handed.
    struct engine_bound_component
    {
        const runtime::engine_services* made_with{nullptr};
        const runtime::engine_services* set_with{nullptr};
        std::string label;
    };

    // A behaviour made by a factory that takes the loading scene's services.
    struct engine_bound_behavior final : runtime::behavior
    {
        explicit engine_bound_behavior(const runtime::engine_services* services) : made_with{services} {}

        const runtime::engine_services* made_with;
    };

    // A component no one registered: a save keeps it as a placeholder.
    struct unnamed_component
    {
        int value{0};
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

    // Bit-for-bit equality of two rotations (core::math::quat has no operator==).
    bool same_rotation(const core::math::quat& a, const core::math::quat& b)
    {
        return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z;
    }

    // Instantiates the document @p text into a fresh scene and saves that scene again.
    std::string resave(const std::string& text)
    {
        const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text);
        REQUIRE(document.has_value());
        scene_fixture copy;
        runtime::instantiate(*document, copy.scene.root);
        return runtime::save_scene(copy.scene).to_string();
    }

    // A hand-written scene file with an engine component, the test component, a placeholder, an entry of an
    // unknown type and a disabled node.
    constexpr const char* k_written_scene = R"({
    "format": "alphaengine.scene",
    "version": 1,
    "nodes": [
        {
            "id": 1,
            "name": "lamp",
            "parent": null,
            "active": true,
            "transform": {"position": [0.5, -2, 3.25], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "light", "fields": {"kind": "point", "color": [1, 0.5, 0.25], "intensity": 2.5, "range": 12}},
                {"type": "test_tagged", "fields": {"speed": 0.1, "count": -7, "enabled": false, "label": "shade",
                                                   "offset": [0.1, 0.2, 0.3], "feeling": "curious"}}
            ]
        },
        {
            "id": 2,
            "name": "bulb",
            "parent": 1,
            "active": false,
            "transform": {"position": [0, 0, 1], "rotation": [0.70710677, 0, 0.70710677, 0], "scale": [2, 2, 2]},
            "components": [
                {"type": "mesh", "placeholder": "built in code"},
                {"type": "does_not_exist", "fields": {"anything": [1, 2, 3]}}
            ]
        },
        {
            "id": 3,
            "name": "",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": []
        }
    ]
}
)";
} // namespace

REFLECT_TYPES()
{
    registry.register_component<tagged_component>("test_tagged")
        .field("speed", &tagged_component::speed)
        .field("count", &tagged_component::count)
        .field("enabled", &tagged_component::enabled)
        .field("label", &tagged_component::label)
        .field("offset", &tagged_component::offset)
        .field("feeling", &tagged_component::feeling)
        .enumerators({{"calm", static_cast<int64_t>(mood::calm)},
                      {"curious", static_cast<int64_t>(mood::curious)},
                      {"cross", static_cast<int64_t>(mood::cross)}});

    registry
        .register_component<engine_bound_component>("test_engine_bound",
                                                    [](const runtime::engine_services* services)
                                                    { return engine_bound_component{.made_with = services}; })
        .field(
            "label",
            [](const engine_bound_component& c) { return c.label; },
            [](engine_bound_component& c, std::string value, const runtime::engine_services* services)
            {
                c.label = std::move(value);
                c.set_with = services;
            });
    registry.register_behavior<engine_bound_behavior>("test_engine_bound_behavior",
                                                      [](const runtime::engine_services* services)
                                                      { return std::make_unique<engine_bound_behavior>(services); });
}

TEST_CASE("scene serializer: a scene built in code saves, loads and saves again byte for byte")
{
    scene_fixture original;
    runtime::scene& scene = original.scene;
    runtime::node& parent = scene.create_node(core::string_id{"parent"});
    runtime::node& child = scene.create_node(core::string_id{"child"}, &parent);
    runtime::node& sibling = scene.create_node(core::string_id{"sibling"});
    parent.transform.set_position(core::math::vec3{0.1f, 1.0f / 3.0f, -1.0e-7f});
    parent.transform.set_quaternion(core::math::quat{0.9f, 0.1f, -0.3f, 0.2f});
    parent.transform.set_scale(core::math::vec3{1.5f, 1.5f, 0.25f});
    child.transform.set_position(core::math::vec3{123456.789f, -0.0f, 2.0f});
    child.add_component(
        tagged_component{0.3f, 42, false, "quoted \"label\" with unicode \xc3\xa9", {1, 2, 3}, mood::cross});
    sibling.add_component(unnamed_component{5});
    sibling.set_active(false);

    const runtime::scene_document saved = runtime::save_scene(scene);
    CHECK(saved.node_count() == 3);
    const std::string first = saved.to_string();

    // The document is the format the header describes: parents before children, ids and parent links.
    const nlohmann::json json = nlohmann::json::parse(first);
    CHECK(json["format"] == "alphaengine.scene");
    CHECK(json["version"] == 4);
    REQUIRE(json["nodes"].size() == 3);
    CHECK(json["nodes"][0]["name"] == "parent");
    CHECK(json["nodes"][0]["parent"].is_null());
    CHECK(json["nodes"][1]["name"] == "child");
    CHECK(json["nodes"][1]["parent"] == json["nodes"][0]["id"]);
    CHECK(json["nodes"][2]["name"] == "sibling");
    CHECK(json["nodes"][2]["active"] == false);
    CHECK(json["nodes"][2]["components"][0].contains("placeholder"));

    const std::string second = resave(first);
    CHECK(second == first);
    CHECK(resave(second) == first);

    // The text of a parsed document prints back unchanged.
    const auto reparsed = runtime::scene_document::parse(first);
    REQUIRE(reparsed.has_value());
    CHECK(reparsed->to_string() == first);
}

TEST_CASE("scene serializer: loading restores the nodes, poses, fields and flags exactly")
{
    scene_fixture original;
    runtime::node& source = original.scene.create_node(core::string_id{"source"});
    source.transform.set_position(core::math::vec3{0.1f, 0.2f, 0.3f});
    source.transform.set_quaternion(core::math::quat{0.5f, 0.5f, 0.5f, 0.5f});
    source.transform.set_scale(core::math::vec3{3.0f, 0.5f, 1.0f / 7.0f});
    source.add_component(tagged_component{0.7f, 9, false, "label", {0.5f, -0.5f, 1.0f / 3.0f}, mood::curious});
    original.scene.create_node(core::string_id{"inner"}, &source).set_active(false);

    const auto document = runtime::scene_document::parse(runtime::save_scene(original.scene).to_string());
    REQUIRE(document.has_value());
    scene_fixture loaded;
    const std::vector<runtime::node*> roots = runtime::instantiate(*document, loaded.scene.root);
    REQUIRE(roots.size() == 1);
    runtime::node& copy = *roots.front();

    CHECK(copy.name() == core::string_id{"source"});
    CHECK(copy.parent() == &loaded.scene.root);
    CHECK(copy.transform.get_position() == source.transform.get_position());
    CHECK(same_rotation(copy.transform.get_quaternion(), source.transform.get_quaternion()));
    CHECK(copy.transform.get_scale() == source.transform.get_scale());

    const tagged_component* fields = copy.get_component<tagged_component>();
    REQUIRE(fields != nullptr);
    CHECK(fields->speed == 0.7f);
    CHECK(fields->count == 9);
    CHECK_FALSE(fields->enabled);
    CHECK(fields->label == "label");
    CHECK(fields->offset == core::math::vec3{0.5f, -0.5f, 1.0f / 3.0f});
    CHECK(fields->feeling == mood::curious);

    REQUIRE(copy.children().size() == 1);
    CHECK(copy.children().front()->name() == core::string_id{"inner"});
    CHECK_FALSE(copy.children().front()->is_active());
}

TEST_CASE("scene serializer: a position far from the origin round-trips exactly")
{
    scene_fixture original;
    runtime::node& far = original.scene.create_node(core::string_id{"far"});
    far.transform.set_position(core::math::dvec3{100000.0001, -100000.0001, 0.1});

    const std::string text = runtime::save_scene(original.scene).to_string();
    CHECK(text.find("100000.0001") != std::string::npos);
    const auto document = runtime::scene_document::parse(text);
    REQUIRE(document.has_value());
    scene_fixture loaded;
    const std::vector<runtime::node*> roots = runtime::instantiate(*document, loaded.scene.root);
    REQUIRE(roots.size() == 1);
    CHECK(roots.front()->transform.get_position() == core::math::dvec3{100000.0001, -100000.0001, 0.1});
    CHECK(runtime::save_scene(loaded.scene).to_string() == text);
}

TEST_CASE("scene serializer: a hand-written file keeps its placeholders and unknown entries across a resave")
{
    const auto document = runtime::scene_document::parse(k_written_scene);
    REQUIRE(document.has_value());
    CHECK(document->node_count() == 3);

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    const std::vector<runtime::node*> roots = runtime::instantiate(*document, scene.root);
    REQUIRE(roots.size() == 2);

    runtime::node* lamp = scene.find(core::string_id{"lamp"});
    REQUIRE(lamp != nullptr);
    const runtime::light_component* light = lamp->get_component<runtime::light_component>();
    REQUIRE(light != nullptr);
    REQUIRE(light->get() != nullptr);
    CHECK(light->get()->intensity == 2.5f);
    const tagged_component* tagged = lamp->get_component<tagged_component>();
    REQUIRE(tagged != nullptr);
    CHECK(tagged->count == -7);
    CHECK(tagged->feeling == mood::curious);

    runtime::node* bulb = scene.find(core::string_id{"bulb"});
    REQUIRE(bulb != nullptr);
    CHECK(bulb->parent() == lamp);
    CHECK_FALSE(bulb->is_active());
    const runtime::placeholder_component* parked = bulb->get_component<runtime::placeholder_component>();
    REQUIRE(parked != nullptr);
    CHECK(parked->entries.size() == 2);

    const std::string first = runtime::save_scene(scene).to_string();
    const nlohmann::json saved = nlohmann::json::parse(first);
    const nlohmann::json written = nlohmann::json::parse(k_written_scene);
    // Every entry comes back as it was written, the placeholders in their places.
    CHECK(saved["nodes"][1]["components"] == written["nodes"][1]["components"]);
    CHECK(saved["nodes"][0]["components"][0]["fields"]["kind"] == "point");
    CHECK(saved["nodes"][0]["components"][1] == written["nodes"][0]["components"][1]);

    CHECK(resave(first) == first);
    scenes.quit();
}

TEST_CASE("scene serializer: a save leaves out nodes queued for destruction")
{
    scene_fixture fixture;
    fixture.scene.create_node(core::string_id{"kept"});
    runtime::node& doomed = fixture.scene.create_node(core::string_id{"doomed"});
    fixture.scene.create_node(core::string_id{"doomed child"}, &doomed);
    fixture.scene.destroy_node(doomed);

    const runtime::scene_document saved = runtime::save_scene(fixture.scene);
    CHECK(saved.node_count() == 1);
    fixture.scene.apply_deferred();
}

TEST_CASE("scene serializer: a subtree saves as a prefab that instantiates as often as needed")
{
    scene_fixture fixture;
    runtime::node& prefab_root = fixture.scene.create_node(core::string_id{"crate"});
    prefab_root.transform.set_position(core::math::vec3{4.0f, 5.0f, 6.0f});
    fixture.scene.create_node(core::string_id{"lid"}, &prefab_root)
        .add_component(tagged_component{2.0f, 1, true, "lid", {}, mood::calm});
    fixture.scene.create_node(core::string_id{"unrelated"});

    const runtime::prefab_document prefab = runtime::save_subtree(prefab_root);
    CHECK(prefab.node_count() == 2);

    runtime::node& holder = fixture.scene.create_node(core::string_id{"holder"});
    const std::vector<runtime::node*> first = runtime::instantiate(prefab, holder);
    const std::vector<runtime::node*> second = runtime::instantiate(prefab, holder);
    REQUIRE(first.size() == 1);
    REQUIRE(second.size() == 1);
    CHECK(first.front() != second.front());
    CHECK(holder.children().size() == 2);
    for (runtime::node* copy : {first.front(), second.front()})
    {
        CHECK(copy->name() == core::string_id{"crate"});
        CHECK(copy->transform.get_position() == core::math::vec3{4.0f, 5.0f, 6.0f});
        REQUIRE(copy->children().size() == 1);
        const tagged_component* lid = copy->children().front()->get_component<tagged_component>();
        REQUIRE(lid != nullptr);
        CHECK(lid->label == "lid");
    }
}

TEST_CASE("scene serializer: documents that are not scene documents are rejected with a reason")
{
    const char* const rejected[] = {
        "",
        "{ not json",
        "[1, 2, 3]",
        "\"alphaengine.scene\"",
        R"({"version": 1, "nodes": []})",
        R"({"format": "something.else", "version": 1, "nodes": []})",
        R"({"format": "alphaengine.scene", "nodes": []})",
        R"({"format": "alphaengine.scene", "version": "1", "nodes": []})",
        R"({"format": "alphaengine.scene", "version": 5, "nodes": []})",
        R"({"format": "alphaengine.scene", "version": 0, "nodes": []})",
        R"({"format": "alphaengine.scene", "version": 1})",
        R"({"format": "alphaengine.scene", "version": 1, "nodes": {}})",
    };
    for (const char* text : rejected)
    {
        CAPTURE(text);
        std::string error;
        CHECK_FALSE(runtime::scene_document::parse(text, &error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("scene serializer: malformed entries inside a valid document are skipped or kept, never fatal")
{
    const auto document = runtime::scene_document::parse(R"({
        "format": "alphaengine.scene",
        "version": 1,
        "nodes": [
            42,
            "a string",
            {"id": 1, "name": "first", "transform": "sideways", "components": "none"},
            {"id": 2, "name": "orphan", "parent": 99,
             "transform": {"position": [1, 2], "rotation": [0, 0, 0, 0], "scale": ["a", "b", "c"]},
             "components": [7, {"type": 3}, {"no type": true},
                            {"type": "test_tagged", "fields": {"count": "many", "speed": 0.5, "feeling": "angry",
                                                               "unknown": 1}}]},
            {"id": 1, "name": "duplicate id", "parent": "1",
             "components": [{"type": "test_tagged", "fields": "not an object"}]},
            {"id": 3, "name": "child of first", "parent": 1, "active": "no"},
            {}
        ]
    })");
    REQUIRE(document.has_value());

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scene_fixture fixture;
    const std::vector<runtime::node*> roots = runtime::instantiate(*document, fixture.scene.root);

    // Every object entry makes a node; the two that are not objects do not.
    CHECK(fixture.scene.node_count() == 5);
    CHECK(roots.size() == 4);

    runtime::node* orphan = fixture.scene.find(core::string_id{"orphan"});
    REQUIRE(orphan != nullptr);
    CHECK(orphan->parent() == &fixture.scene.root);
    // A transform array of the wrong length or type is ignored, and a zero rotation normalises to none.
    CHECK(orphan->transform.get_position() == core::math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(orphan->transform.get_scale() == core::math::vec3{1.0f, 1.0f, 1.0f});
    CHECK(same_rotation(orphan->transform.get_quaternion(), core::math::quat{}));
    const tagged_component* tagged = orphan->get_component<tagged_component>();
    REQUIRE(tagged != nullptr);
    // The fields that decoded were applied; the rest kept their defaults.
    CHECK(tagged->speed == 0.5f);
    CHECK(tagged->count == 0);
    CHECK(tagged->feeling == mood::calm);
    const runtime::placeholder_component* parked = orphan->get_component<runtime::placeholder_component>();
    REQUIRE(parked != nullptr);
    CHECK(parked->entries.size() == 3);

    // An entry whose fields are not an object still attaches, with its defaults.
    runtime::node* duplicate = fixture.scene.find(core::string_id{"duplicate id"});
    REQUIRE(duplicate != nullptr);
    CHECK(duplicate->parent() == &fixture.scene.root);
    REQUIRE(duplicate->get_component<tagged_component>() != nullptr);
    CHECK(duplicate->get_component<tagged_component>()->speed == 1.0f);

    // Children name the first node that used an id.
    runtime::node* child = fixture.scene.find(core::string_id{"child of first"});
    REQUIRE(child != nullptr);
    CHECK(child->parent() == fixture.scene.find(core::string_id{"first"}));
    CHECK(child->is_active());

    // What was loaded saves again without trouble.
    const runtime::scene_document saved = runtime::save_scene(fixture.scene);
    CHECK(saved.node_count() == 5);
}

TEST_CASE("scene serializer: instantiate refuses a parent outside any scene")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const auto document = runtime::scene_document::parse(k_written_scene);
    REQUIRE(document.has_value());
    runtime::node loose;
    CHECK(runtime::instantiate(*document, loose).empty());
    CHECK(loose.children().empty());
}

TEST_CASE("scene serializer: load_scene reads a file into a scene named after it, and refuses a bad one")
{
    tests::temporary_directory directory;
    const std::filesystem::path good = directory.write_file("forest.scene.json", k_written_scene);
    const std::filesystem::path bad = directory.write_file("broken.scene.json", "{\"format\": \"alphaengine.scene\"");

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();

    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK(runtime::load_scene(scenes, bad) == nullptr);
        CHECK(runtime::load_scene(scenes, directory.path() / "missing.scene.json") == nullptr);
    }
    CHECK(scenes.scene_count() == 1);

    runtime::scene* loaded = runtime::load_scene(scenes, good, true);
    REQUIRE(loaded != nullptr);
    CHECK(scenes.scene_count() == 2);
    CHECK(scenes.find(core::string_id{"forest"}) == loaded);
    CHECK(loaded->world() == &world);
    CHECK(loaded->node_count() == 3);
    CHECK(loaded->find(core::string_id{"bulb"}) != nullptr);
    CHECK(loaded->source_path() == good);
    CHECK(scenes.persistent_scene().source_path().empty());

    // Saved through the file API and loaded again, it replaces the scene of the same name.
    const std::filesystem::path resaved = directory.path() / "forest.json";
    REQUIRE(runtime::save_scene(*loaded, resaved));
    runtime::scene* replaced = runtime::load_scene(scenes, resaved, true);
    REQUIRE(replaced != nullptr);
    CHECK(scenes.scene_count() == 2);
    CHECK(replaced->node_count() == 3);
    CHECK(replaced->source_path() == resaved);
    CHECK(runtime::save_scene(*replaced).to_string() == tests::read_file(resaved));

    scenes.quit();
}

TEST_CASE("scene serializer: a scene saves by default to the file it came from, or to one named after it")
{
    scene_fixture built;
    CHECK(runtime::default_scene_path(built.scene, "arena") == std::filesystem::path{"scenes"} / "arena.scene.json");
    CHECK(runtime::default_scene_path(built.scene, "") == std::filesystem::path{"scenes"} / "scene.scene.json");

    built.scene.set_source_path("levels/forest.scene.json");
    CHECK(runtime::default_scene_path(built.scene, "arena") == std::filesystem::path{"levels/forest.scene.json"});
}

TEST_CASE("scene serializer: factories and setters that take services get those of the scene loaded into")
{
    constexpr const char* text = R"({
    "format": "alphaengine.scene",
    "version": 1,
    "nodes": [
        {
            "id": 1,
            "name": "bound",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "test_engine_bound", "fields": {"label": "wired"}},
                {"type": "test_engine_bound_behavior", "fields": {}}
            ]
        }
    ]
})";
    const auto document = runtime::scene_document::parse(text);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    const runtime::engine_services services;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    const std::vector<runtime::node*> roots = runtime::instantiate(*document, scene.root);
    REQUIRE(roots.size() == 1);
    const auto* component = roots.front()->get_component<engine_bound_component>();
    REQUIRE(component != nullptr);
    CHECK(component->label == "wired");
    CHECK(component->made_with == &services);
    CHECK(component->set_with == &services);
    const auto* holder = roots.front()->get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    const auto* logic = holder->get_as<engine_bound_behavior>();
    REQUIRE(logic != nullptr);
    CHECK(logic->made_with == &services);

    scenes.quit();
}

TEST_CASE("scene serializer: a scene no engine made hands its factories and setters no services")
{
    constexpr const char* text = R"({
    "format": "alphaengine.scene",
    "version": 1,
    "nodes": [
        {
            "id": 1,
            "name": "bound",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "test_engine_bound", "fields": {"label": "loose"}}]
        }
    ]
})";
    const auto document = runtime::scene_document::parse(text);
    REQUIRE(document.has_value());

    scene_fixture fixture;
    const std::vector<runtime::node*> roots = runtime::instantiate(*document, fixture.scene.root);
    REQUIRE(roots.size() == 1);
    const auto* component = roots.front()->get_component<engine_bound_component>();
    REQUIRE(component != nullptr);
    CHECK(component->label == "loose");
    CHECK(component->made_with == nullptr);
    CHECK(component->set_with == nullptr);
}

TEST_CASE("scene serializer: every scene file of the test fixtures reads and saves again byte for byte")
{
    // ALPHAENGINE_SOURCE_DIR is the repository root, which the test target defines; the engine's own scene files, as a
    // save writes them, are the test fixtures' (tests/fixtures/). With no engine behind the test, an entry the load
    // cannot rebuild (a game module's behaviour, a mesh with no asset cache) is kept as it was written, so what this
    // checks is that each file is exactly what a save writes.
    const std::filesystem::path tests_root = std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures";
    REQUIRE(std::filesystem::is_directory(tests_root));
    int count = 0;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator{tests_root})
    {
        if (!entry.is_regular_file() || !core::os::path_to_utf8(entry.path().filename()).ends_with(".scene.json"))
        {
            continue;
        }
        INFO(core::os::path_to_utf8(entry.path()));
        // A save writes LF line endings; git may check the file out with CRLF.
        std::string text = tests::read_file(entry.path());
        std::erase(text, '\r');
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        CHECK(resave(text) == text);
        ++count;
    }
    CHECK(count > 0);
}

namespace
{
    // The object files of the split scene @p scene, by file name, with their text.
    std::map<std::string, std::string> object_files(const std::filesystem::path& scene)
    {
        std::map<std::string, std::string> files;
        const std::filesystem::path directory = assets::scene_objects_directory(scene);
        if (!std::filesystem::is_directory(directory))
        {
            return files;
        }
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator{directory})
        {
            files.emplace(core::os::path_to_utf8(entry.path().filename()), tests::read_file(entry.path()));
        }
        return files;
    }

    // Marks every object file of @p scene as last written long ago, so a later save that rewrites one shows.
    void age_object_files(const std::filesystem::path& scene)
    {
        const auto long_ago = std::filesystem::file_time_type::clock::now() - std::chrono::hours{24};
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::directory_iterator{assets::scene_objects_directory(scene)})
        {
            std::filesystem::last_write_time(entry.path(), long_ago);
        }
    }

    // The object files of @p scene a save wrote since age_object_files.
    std::set<std::string> rewritten_object_files(const std::filesystem::path& scene)
    {
        const auto recent = std::filesystem::file_time_type::clock::now() - std::chrono::hours{1};
        std::set<std::string> rewritten;
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::directory_iterator{assets::scene_objects_directory(scene)})
        {
            if (std::filesystem::last_write_time(entry.path()) > recent)
            {
                rewritten.insert(core::os::path_to_utf8(entry.path().filename()));
            }
        }
        return rewritten;
    }

    // The name of the object file the object @p id is saved to.
    std::string object_file_of(const core::guid& id)
    {
        return id.to_string() + std::string{assets::scene_object_extension};
    }

    // The name of the object file @p target is saved to.
    std::string object_file_of(const runtime::node& target)
    {
        return object_file_of(target.object_id());
    }

    // Saves the split scene @p path of an object per name in @p names, and gives their GUIDs.
    std::vector<core::guid> save_split_scene(const std::filesystem::path& path, const std::vector<std::string>& names)
    {
        scene_fixture original;
        for (const std::string& name : names)
        {
            original.scene.create_node(core::string_id{name});
        }
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
        std::vector<core::guid> ids;
        for (const runtime::node* top : original.scene.root.children())
        {
            ids.push_back(top->object_id());
        }
        return ids;
    }

    // The text of each object file of the split scene @p scene, by the object it gives; an object two files give has
    // both texts.
    std::map<core::guid, std::string> objects_on_disk(const std::filesystem::path& scene)
    {
        std::map<core::guid, std::string> objects;
        for (const auto& [name, text] : object_files(scene))
        {
            const std::optional<assets::scene_object_header> header =
                assets::read_scene_object_header(assets::scene_objects_directory(scene) / name);
            objects[header.has_value() ? header->id : core::guid{}] += text;
        }
        return objects;
    }

    // A directory's files, which fail to be listed or written as those of a disk or a network share can.
    struct faulty_files final : core::vfs_mount
    {
        explicit faulty_files(const std::filesystem::path& root) : inner{root} {}

        std::string describe() const override
        {
            return inner.describe();
        }

        bool exists(const std::string& relative) const override
        {
            return inner.exists(relative);
        }

        bool read(const std::string& relative, std::vector<std::byte>& out, std::string& error) const override
        {
            return inner.read(relative, out, error);
        }

        std::filesystem::path native_path(const std::string& relative) const override
        {
            return inner.native_path(relative);
        }

        std::optional<std::filesystem::file_time_type> last_write_time(const std::string& relative) const override
        {
            return inner.last_write_time(relative);
        }

        bool writable() const override
        {
            return true;
        }

        bool write(const std::string& relative, const void* data, std::size_t size, std::string& error) override
        {
            if (!locked.empty() && relative.ends_with(locked))
            {
                error = "the file is in use";
                return false;
            }
            return inner.write(relative, data, size, error);
        }

        void list(const std::string& relative, std::vector<std::string>& names) const override
        {
            if (!lists_nothing)
            {
                inner.list(relative, names);
            }
        }

        bool remove(const std::string& relative, std::string& error) override
        {
            return inner.remove(relative, error);
        }

        core::directory_mount inner;
        // The file whose name ends in this cannot be written.
        std::string locked;
        // Whether a directory's listing comes back empty.
        bool lists_nothing{false};
    };

    // The faulty_files of the directory @p root, mounted while this lives.
    struct faulty_mount
    {
        explicit faulty_mount(const std::filesystem::path& root) : files{std::make_shared<faulty_files>(root)}
        {
            core::default_vfs().mount(files);
        }

        ~faulty_mount()
        {
            core::default_vfs().unmount_all();
        }

        faulty_mount(const faulty_mount&) = delete;
        faulty_mount& operator=(const faulty_mount&) = delete;

        std::shared_ptr<faulty_files> files;
    };

    // The names of @p scene's top-level nodes, in order.
    std::vector<std::string> top_level_names(const runtime::scene& scene)
    {
        std::vector<std::string> names;
        for (const runtime::node* top : scene.root.children())
        {
            names.emplace_back(top->name().view());
        }
        return names;
    }

    // A scene manager with no engine, quit when the test is done.
    struct scenes_fixture
    {
        scenes_fixture()
        {
            scenes.init();
        }

        ~scenes_fixture()
        {
            scenes.quit();
        }

        scenes_fixture(const scenes_fixture&) = delete;
        scenes_fixture& operator=(const scenes_fixture&) = delete;

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
    };
} // namespace

TEST_CASE("scene serializer: a split scene saves one file per object, loads back and saves again unchanged")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "levels" / "forest.scene.json";
    scene_fixture original;
    runtime::scene& scene = original.scene;
    runtime::node& tree = scene.create_node(core::string_id{"tree"});
    runtime::node& leaf = scene.create_node(core::string_id{"leaf"}, &tree);
    runtime::node& rock = scene.create_node(core::string_id{"rock"});
    runtime::node& lamp = scene.create_node(core::string_id{"lamp"});
    leaf.add_component(tagged_component{0.5f, 3, true, "green", {0, 0, 1}, mood::curious});
    rock.transform.set_position(core::math::vec3{1.0f, 2.0f, 3.0f});
    lamp.set_active(false);

    REQUIRE(runtime::save_scene(scene, path, runtime::scene_layout::split));
    CHECK(scene.source_split());
    CHECK_FALSE(tree.object_id().is_nil());
    CHECK(leaf.object_id().is_nil());
    CHECK(tree.object_order() < rock.object_order());
    CHECK(rock.object_order() < lamp.object_order());

    // The scene file holds no nodes; each top-level node is a file of its own with ids local to it.
    const nlohmann::json header = nlohmann::json::parse(tests::read_file(path));
    CHECK(header["version"] == 4);
    CHECK(header["layout"] == "split");
    CHECK_FALSE(header.contains("nodes"));
    CHECK(assets::scene_objects_directory(path) == directory.path() / "levels" / "forest.objects");
    std::map<std::string, std::string> files = object_files(path);
    REQUIRE(files.size() == 3);
    const nlohmann::json tree_file = nlohmann::json::parse(files.at(object_file_of(tree)));
    CHECK(tree_file["format"] == "alphaengine.scene.object");
    CHECK(tree_file["guid"] == tree.object_id().to_string());
    REQUIRE(tree_file["nodes"].size() == 2);
    CHECK(tree_file["nodes"][0]["id"] == 1);
    CHECK(tree_file["nodes"][0]["parent"].is_null());
    CHECK(tree_file["nodes"][1]["parent"] == 1);
    CHECK(nlohmann::json::parse(files.at(object_file_of(rock)))["nodes"][0]["id"] == 1);

    // Loaded, the scene has the same nodes in the same order, each top-level one with its file's identity.
    scenes_fixture loaded;
    runtime::scene* again = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(again != nullptr);
    CHECK(again->source_split());
    CHECK(again->node_count() == 4);
    std::vector<runtime::node*> tops;
    for (runtime::node* child : again->root.children())
    {
        tops.push_back(child);
    }
    REQUIRE(tops.size() == 3);
    CHECK(tops[0]->name() == core::string_id{"tree"});
    CHECK(tops[1]->name() == core::string_id{"rock"});
    CHECK(tops[2]->name() == core::string_id{"lamp"});
    CHECK(tops[0]->object_id() == tree.object_id());
    CHECK(tops[2]->object_id() == lamp.object_id());
    CHECK(tops[1]->transform.get_position().z == 3.0f);
    CHECK_FALSE(tops[2]->is_active());
    REQUIRE(tops[0]->children().size() == 1);
    CHECK(tops[0]->children().front()->get_component<tagged_component>() != nullptr);

    // Saved again, every file is byte for byte what it was, and none is written.
    age_object_files(path);
    REQUIRE(runtime::save_scene(*again, path));
    CHECK(object_files(path) == files);
    CHECK(rewritten_object_files(path).empty());

    // Moving one node rewrites its file alone.
    tops[1]->transform.set_position(core::math::vec3{4.0f, 5.0f, 6.0f});
    REQUIRE(runtime::save_scene(*again, path));
    CHECK(rewritten_object_files(path) == std::set<std::string>{object_file_of(*tops[1])});

    // An added node gets a file of its own after the last; a duplicate gets a new GUID; a removed node's file goes.
    age_object_files(path);
    runtime::node& added = again->create_node(core::string_id{"added"});
    runtime::node& copy = again->clone(*tops[1]);
    again->destroy_node(*tops[2]);
    again->apply_deferred();
    REQUIRE(runtime::save_scene(*again, path));
    files = object_files(path);
    CHECK(files.size() == 4);
    CHECK_FALSE(files.contains(object_file_of(lamp)));
    CHECK(copy.object_id() != tops[1]->object_id());
    CHECK(added.object_order() > tops[1]->object_order());
    CHECK(rewritten_object_files(path) == std::set<std::string>{object_file_of(added), object_file_of(copy)});
}

TEST_CASE("scene serializer: a scene converts between the whole and split forms and keeps its object names")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "arena.scene.json";
    const std::filesystem::path whole_path = directory.write_file("written.scene.json", k_written_scene);

    scenes_fixture fixture;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::scene* scene = runtime::load_scene(fixture.scenes, whole_path, true);
    REQUIRE(scene != nullptr);
    CHECK_FALSE(scene->source_split());
    const std::string whole_text = runtime::save_scene(*scene).to_string();

    REQUIRE(runtime::save_scene(*scene, path, runtime::scene_layout::split));
    const std::map<std::string, std::string> split_files = object_files(path);
    CHECK(split_files.size() == 2);

    // The joined split scene is the whole one, the object keys aside, as the cook ships it.
    const std::optional<std::string> joined = assets::read_scene_source(path);
    REQUIRE(joined.has_value());
    const std::optional<runtime::scene_document> joined_document = runtime::scene_document::parse(*joined);
    REQUIRE(joined_document.has_value());
    CHECK(joined_document->to_string() == whole_text);

    // Whole again: the object files go, and the top-level entries keep their GUIDs.
    REQUIRE(runtime::save_scene(*scene, path, runtime::scene_layout::whole));
    CHECK_FALSE(scene->source_split());
    CHECK(object_files(path).empty());
    const nlohmann::json whole = nlohmann::json::parse(tests::read_file(path));
    CHECK(whole["nodes"][0].contains("guid"));
    CHECK_FALSE(whole["nodes"][1].contains("guid"));

    // And split once more, into files of the same names.
    runtime::scene* reloaded = runtime::load_scene(fixture.scenes, path, true);
    REQUIRE(reloaded != nullptr);
    REQUIRE(runtime::save_scene(*reloaded, path, runtime::scene_layout::split));
    std::set<std::string> names;
    for (const auto& [name, text] : object_files(path))
    {
        names.insert(name);
    }
    std::set<std::string> first_names;
    for (const auto& [name, text] : split_files)
    {
        first_names.insert(name);
    }
    CHECK(names == first_names);
}

TEST_CASE("scene serializer: an unfit object file is left out of its scene with a warning")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.write_file(
        "broken.scene.json", R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    std::filesystem::create_directories(directory.path() / "broken.objects");
    directory.write_file("broken.objects/00000000000000000000000000000001.object.json",
                         R"({"format": "alphaengine.scene.object", "version": 4,
                             "guid": "00000000000000000000000000000001", "order": 1,
                             "nodes": [{"id": 1, "name": "kept", "parent": null}]})");
    directory.write_file("broken.objects/00000000000000000000000000000002.object.json", "{not json");
    directory.write_file("broken.objects/notes.txt", "not an object file");

    // The split scene file's own text holds no nodes and does not parse as a document.
    CHECK_FALSE(runtime::scene_document::parse(tests::read_file(path)).has_value());

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const std::optional<runtime::scene_document> document = runtime::scene_document::read(path);
    REQUIRE(document.has_value());
    CHECK(document->is_split());
    CHECK(document->node_count() == 1);
    CHECK_FALSE(assets::read_scene_source(path).has_value());
}

TEST_CASE("scene serializer: a save of a split scene deletes only the files of objects it loaded or saved")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well", "barn"});
    const std::map<std::string, std::string> before = object_files(path);
    // A merge left its conflict markers in the mill's file, and a second file gives the farm as well.
    const std::string mill = object_file_of(ids[1]);
    const std::string conflict = "<<<<<<< ours\n" + before.at(mill);
    directory.write_file("valley.objects/" + mill, conflict);
    const std::string twin = "z" + object_file_of(ids[0]);
    directory.write_file("valley.objects/" + twin, before.at(object_file_of(ids[0])) + "\n");
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    REQUIRE(top_level_names(*scene) == std::vector<std::string>{"farm", "well", "barn"});

    // With the well removed, and another person's shed there since the load, the well's file alone goes.
    const core::guid shed = *core::guid::parse("00112233445566778899aabbccddeeff");
    directory.write_file("valley.objects/" + object_file_of(shed),
                         R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + shed.to_string() +
                             R"(", "order": 9, "nodes": [{"id": 1, "name": "shed", "parent": null}]})");
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    std::map<std::string, std::string> after = object_files(path);
    CHECK_FALSE(after.contains(object_file_of(ids[2])));
    CHECK(after.contains(object_file_of(shed)));
    CHECK(after.contains(twin));
    CHECK(after.at(mill) == conflict);

    // The merge resolved, the mill is still none of the scene's; nor is the well once it is brought back.
    directory.write_file("valley.objects/" + mill, before.at(mill));
    directory.write_file("valley.objects/" + object_file_of(ids[2]), before.at(object_file_of(ids[2])));
    REQUIRE(runtime::save_scene(*scene, path));
    after = object_files(path);
    CHECK(after.at(mill) == before.at(mill));
    CHECK(after.contains(object_file_of(ids[2])));

    // Converted to the whole form, the scene takes its own files with it and no other.
    REQUIRE(runtime::save_scene(*scene, path, runtime::scene_layout::whole));
    after = object_files(path);
    CHECK(after.size() == 4);
    CHECK_FALSE(after.contains(object_file_of(ids[0])));
    CHECK_FALSE(after.contains(object_file_of(ids[3])));
}

TEST_CASE("scene serializer: a split scene follows an object file renamed while it is loaded")
{
    // The new name is listed before every GUID, or after.
    for (const std::string name : {"0mill.object.json", "mill.object.json"})
    {
        tests::temporary_directory directory;
        const std::filesystem::path path = directory.path() / "valley.scene.json";
        const std::filesystem::path objects = assets::scene_objects_directory(path);
        const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
        const std::string mill = object_file_of(ids[1]);
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        scenes_fixture loaded;
        runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
        REQUIRE(scene != nullptr);

        // The mill moved, its file has its object's name again and the renamed one is gone.
        std::filesystem::rename(objects / mill, objects / name);
        scene->root.children()[1]->transform.set_position(core::math::vec3{9.0f, 0.0f, 0.0f});
        REQUIRE(runtime::save_scene(*scene, path));
        CHECK(object_files(path).size() == 3);
        CHECK(object_files(path).contains(mill));

        // A copy of the file, which the scene knows nothing of, stays and does not hide what is saved after it.
        std::filesystem::copy_file(objects / mill, objects / name);
        scene->root.children()[1]->transform.set_position(core::math::vec3{12.0f, 0.0f, 0.0f});
        REQUIRE(runtime::save_scene(*scene, path));
        CHECK(object_files(path).size() == 4);
        {
            scenes_fixture again;
            const runtime::scene* whole = runtime::load_scene(again.scenes, path, true);
            REQUIRE(whole != nullptr);
            REQUIRE(whole->root.children().size() == 3u);
            CHECK(whole->root.children()[1]->transform.get_position().x == 12.0f);
        }
        std::filesystem::remove(objects / name);

        // The mill removed, its renamed file goes with it.
        std::filesystem::rename(objects / mill, objects / name);
        scene->destroy_node(*scene->root.children()[1]);
        scene->apply_deferred();
        REQUIRE(runtime::save_scene(*scene, path));
        CHECK(object_files(path).size() == 2);
        CHECK_FALSE(object_files(path).contains(name));
    }
}

TEST_CASE("scene serializer: a scene saved over another replaces it, and knows its files there from then on")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::filesystem::path other = directory.path() / "town.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::vector<core::guid> town = save_split_scene(other, {"inn", "forge"});
    const std::string inn = object_files(other).at(object_file_of(town[0]));
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    REQUIRE(runtime::save_scene(*scene, other));
    CHECK(object_files(other) == object_files(path));

    // The removed mill's file goes, and the inn's, brought back by another program, stays.
    directory.write_file("town.objects/" + object_file_of(town[0]), inn);
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, other));
    const std::map<std::string, std::string> after = object_files(other);
    CHECK(after.size() == 2);
    CHECK(after.contains(object_file_of(ids[0])));
    CHECK(after.contains(object_file_of(town[0])));
    CHECK(object_files(path).size() == 2);

    // A scene built from this one's nodes that takes its path knows no file there, so its save deletes none.
    runtime::scene& copy = loaded.scenes.load(core::string_id{"copy"}, runtime::load_mode::additive);
    runtime::instantiate(runtime::save_scene(*scene), copy.root);
    copy.set_source_path(path);
    copy.set_source_split(true);
    REQUIRE(runtime::save_scene(copy, path));
    CHECK(object_files(path).size() == 2);
}

TEST_CASE("scene serializer: a file the scene does not know keeps its text when an object takes its name")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::string mill = object_file_of(ids[1]);
    const std::string text = object_files(path).at(mill);
    const std::string conflict = "<<<<<<< ours\n" + text;
    directory.write_file("valley.objects/mill.object.json", text);
    directory.write_file("valley.objects/" + mill, conflict);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    REQUIRE(top_level_names(*scene) == std::vector<std::string>{"farm", "mill"});
    // A second save finds the copy the first made and adds none.
    for (int save = 0; save < 2; ++save)
    {
        REQUIRE(runtime::save_scene(*scene, path));
        const std::map<std::string, std::string> after = object_files(path);
        CHECK(after.size() == 3);
        CHECK(after.at(mill) == text);
        CHECK(std::count_if(after.begin(), after.end(), [&](const auto& file) { return file.second == conflict; }) ==
              1);
    }
}

TEST_CASE("scene serializer: a split scene keeps the file of an instance whose prefab cannot be read")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "well", "barn"});
    const std::filesystem::path prefab = directory.path() / "well.prefab.json";
    directory.write_file(
        "valley.objects/" + object_file_of(ids[1]),
        R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + ids[1].to_string() +
            R"(", "order": 1.5, "nodes": [{"id": 1, "name": "well", "parent": null, "prefab": ")" +
            core::os::generic_path_to_utf8(prefab) +
            R"("}, {"id": 2, "name": "bucket", "parent": 1}, {"id": 3, "name": "path", "parent": null}]})");
    const std::map<std::string, std::string> before = object_files(path);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    // The bucket below the well and the path beside it come up with the well alone, so no save writes them again.
    CHECK(top_level_names(*scene) == std::vector<std::string>{"farm", "barn"});
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);

    // With the prefab back, so is the instance.
    directory.write_file(
        "well.prefab.json",
        R"({"format": "alphaengine.scene", "version": 4, "nodes": [{"id": 1, "name": "well", "parent": null}]})");
    scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    CHECK(top_level_names(*scene) == std::vector<std::string>{"farm", "well", "path", "barn"});
    CHECK(scene->node_count() == 5);
}

TEST_CASE("scene serializer: an object that is in the scene but not saved keeps its file")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::string mill = object_files(path).at(object_file_of(ids[1]));
    const std::filesystem::path prefab =
        directory.write_file("crate.prefab.json",
                             R"({"format": "alphaengine.scene", "version": 4, "nodes": [
                                    {"id": 1, "name": "crate", "parent": null}, {"id": 2, "name": "lid", "parent": 1}]})");
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    runtime::node* crate = runtime::instantiate_prefab(core::os::generic_path_to_utf8(prefab), scene->root);
    REQUIRE(crate != nullptr);
    REQUIRE(crate->children().size() == 1);
    // A prefab instance saves no node added below its root's own children, such as the mill below the crate's lid.
    crate->children()[0]->add(*scene->root.children()[1]);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 3);
    CHECK(object_files(path).at(object_file_of(ids[1])) == mill);

    // Below the root itself it is saved with the instance, and its own file goes.
    crate->add(*crate->children()[0]->children()[0]);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 2);
    CHECK_FALSE(object_files(path).contains(object_file_of(ids[1])));
}

TEST_CASE("scene serializer: an object file named in upper case keeps its object through a save")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::filesystem::path objects = assets::scene_objects_directory(path);
    std::string upper = ids[0].to_string();
    std::transform(upper.begin(),
                   upper.end(),
                   upper.begin(),
                   [](char c) { return c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c; });
    std::filesystem::remove(objects / object_file_of(ids[0]));
    directory.write_file("valley.objects/" + upper + std::string{assets::scene_object_extension},
                         R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + ids[0].to_string() +
                             R"(", "order": 1, "nodes": [{"id": 1, "name": "farm", "parent": null}]})");

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 2);
    scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    CHECK(top_level_names(*scene) == std::vector<std::string>{"farm", "mill"});

    // Removed, the farm takes its file with it whatever the name's case.
    scene->destroy_node(*scene->root.children()[0]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 1);
}

TEST_CASE("scene serializer: a split scene loaded in part keeps the files of the objects it holds back")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "levels" / "valley.scene.json";
    std::vector<core::guid> ids;
    {
        scene_fixture original;
        for (const char* name : {"farm", "mill", "well", "barn"})
        {
            original.scene.create_node(core::string_id{name});
        }
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
        for (runtime::node* top : original.scene.root.children())
        {
            ids.push_back(top->object_id());
        }
    }
    const std::map<std::string, std::string> before = object_files(path);
    REQUIRE(before.size() == 4);

    // Loaded with the farm and the well, the scene holds back the mill and the barn.
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[2]}, true);
    REQUIRE(scene != nullptr);
    CHECK(scene->node_count() == 2);
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[1], ids[3]});

    // The well moves and a new object is made; the save rewrites the well's file alone, adds the new one's and
    // leaves the held-back objects' files as they were.
    age_object_files(path);
    runtime::node* well = nullptr;
    for (runtime::node* top : scene->root.children())
    {
        if (top->object_id() == ids[2])
        {
            well = top;
        }
    }
    REQUIRE(well != nullptr);
    well->transform.set_position(core::math::vec3{4.0f, 0.0f, 0.0f});
    runtime::node& pond = scene->create_node(core::string_id{"pond"});
    REQUIRE(runtime::save_scene(*scene, path));
    std::map<std::string, std::string> after = object_files(path);
    CHECK(after.size() == 5);
    CHECK(rewritten_object_files(path) == std::set<std::string>{object_file_of(*well), object_file_of(pond)});
    for (const int held : {1, 3})
    {
        const std::string name = ids[held].to_string() + std::string{assets::scene_object_extension};
        CHECK(after.at(name) == before.at(name));
    }

    // A partly loaded scene is not written whole: that would lose what it holds back.
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(runtime::save_scene(*scene, directory.path() / "whole.scene.json", runtime::scene_layout::whole));
    }

    // The held-back objects load in, and the whole scene saves with no file rewritten.
    CHECK(runtime::load_held_back_objects(*scene, {ids[1], ids[3]}) == 2);
    CHECK(scene->held_back_objects().empty());
    CHECK(scene->node_count() == 5);
    age_object_files(path);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(rewritten_object_files(path).empty());
    CHECK(object_files(path) == after);
}

TEST_CASE("scene serializer: objects held back from a loaded split scene keep their files through a save")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "town.scene.json";
    {
        scene_fixture original;
        original.scene.create_node(core::string_id{"inn"});
        original.scene.create_node(core::string_id{"forge"});
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
    }
    const std::map<std::string, std::string> before = object_files(path);

    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    runtime::node* forge = scene->root.children().back();
    const core::guid forge_id = forge->object_id();
    CHECK(runtime::hold_back_objects(*scene, {forge_id}) == 1);
    CHECK(scene->held_back_objects() == std::set<core::guid>{forge_id});
    // Saved before the forge's node is gone, and after: its file stays either way.
    REQUIRE(runtime::save_scene(*scene, path));
    scene->apply_deferred();
    CHECK(scene->node_count() == 1);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);

    // Removing an object that is loaded still deletes its file.
    runtime::node* inn = scene->root.children().front();
    const std::string inn_file = object_file_of(*inn);
    scene->destroy_node(*inn);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK_FALSE(object_files(path).contains(inn_file));
    CHECK(object_files(path).size() == 1);

    // A whole scene holds nothing back, not even an object it has.
    const std::filesystem::path whole_path = directory.path() / "village.scene.json";
    {
        scene_fixture original;
        original.scene.create_node(core::string_id{"cart"});
        REQUIRE(runtime::save_scene(original.scene, whole_path, runtime::scene_layout::whole));
    }
    runtime::scene* whole = runtime::load_scene(loaded.scenes, whole_path, true);
    REQUIRE(whole != nullptr);
    REQUIRE(whole->root.children().size() == 1u);
    // The whole form names no objects, so the cart is given a GUID here, as a hold-back of a split scene would find.
    const core::guid cart_id = *core::guid::parse("00112233445566778899aabbccddeeff");
    whole->root.children().front()->set_object_id(cart_id);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(runtime::hold_back_objects(*whole, {cart_id}) == 0);
    CHECK(whole->held_back_objects().empty());
    CHECK(whole->node_count() == 1);
}

TEST_CASE("scene serializer: a partly loaded scene saved elsewhere carries the files of the objects it holds back")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "harbour.scene.json";
    std::vector<core::guid> ids;
    {
        scene_fixture original;
        for (const char* name : {"pier", "crane", "boat"})
        {
            original.scene.create_node(core::string_id{name});
        }
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
        for (runtime::node* top : original.scene.root.children())
        {
            ids.push_back(top->object_id());
        }
    }
    const std::map<std::string, std::string> before = object_files(path);

    // Loaded with the pier alone and saved as another file, as a save as does: the crane's and the boat's files go
    // there too, and the copy loads whole.
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    const std::filesystem::path copy = directory.path() / "copy" / "harbour.scene.json";
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK(object_files(copy) == before);
    scene->set_source_path(copy);
    CHECK(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 2);
    CHECK(scene->node_count() == 3);

    // A held-back object whose file is gone from the source is not carried, and the save is refused.
    runtime::scene* again = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(again != nullptr);
    std::filesystem::remove(assets::scene_objects_directory(path) /
                            (ids[2].to_string() + std::string{assets::scene_object_extension}));
    const std::filesystem::path elsewhere = directory.path() / "elsewhere.scene.json";
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(runtime::save_scene(*again, elsewhere));
    }
    CHECK_FALSE(std::filesystem::exists(elsewhere));
}

TEST_CASE("scene serializer: a held-back object is the GUID its file gives, whatever the file is named")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "market.scene.json";
    std::vector<core::guid> ids;
    {
        scene_fixture original;
        for (const char* name : {"stall", "fountain", "statue"})
        {
            original.scene.create_node(core::string_id{name});
        }
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
        for (runtime::node* top : original.scene.root.children())
        {
            ids.push_back(top->object_id());
        }
    }
    // The fountain's file is named by no GUID, and the statue's by another object's GUID.
    const std::filesystem::path objects = assets::scene_objects_directory(path);
    const auto file_of = [](const core::guid& id)
    { return id.to_string() + std::string{assets::scene_object_extension}; };
    const std::string misnamed = "fountain" + std::string{assets::scene_object_extension};
    const std::string other = file_of(*core::guid::parse("0123456789abcdef0123456789abcdef"));
    std::filesystem::rename(objects / file_of(ids[1]), objects / misnamed);
    std::filesystem::rename(objects / file_of(ids[2]), objects / other);

    scenes_fixture loaded;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    CHECK(scene->node_count() == 1);
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[1], ids[2]});

    // A save keeps both files as they are named.
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).contains(misnamed));
    CHECK(object_files(path).contains(other));

    // Both load in once, each placed among the objects, and a second load makes no copy.
    CHECK(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 2);
    CHECK(scene->held_back_objects().empty());
    CHECK(scene->node_count() == 3);
    CHECK(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 0);
    scene->apply_deferred();
    REQUIRE(scene->root.children().size() == 3u);
    for (std::size_t index = 0; index < 3; ++index)
    {
        CHECK(scene->root.children()[index]->object_id() == ids[index]);
    }

    // Saved whole, the files take their objects' names, as a whole load and save gives them.
    REQUIRE(runtime::save_scene(*scene, path));
    const std::map<std::string, std::string> after = object_files(path);
    CHECK(after.size() == 3u);
    for (const core::guid& id : ids)
    {
        CHECK(after.contains(file_of(id)));
    }
}

TEST_CASE("scene serializer: a held-back object loads in after the last object a join puts before it")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "garden.scene.json";
    std::vector<core::guid> ids;
    {
        scene_fixture original;
        for (const char* name : {"gate", "bench", "hedge"})
        {
            original.scene.create_node(core::string_id{name});
        }
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
        for (runtime::node* top : original.scene.root.children())
        {
            ids.push_back(top->object_id());
        }
    }
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[2]}, true);
    REQUIRE(scene != nullptr);
    // A new object, with no order yet, stands first.
    runtime::node& path_node = scene->create_node(core::string_id{"path"});
    scene->root.insert(path_node, 0);
    REQUIRE_FALSE(std::isfinite(path_node.object_order()));

    // The bench goes between the gate and the hedge, the new object staying first.
    CHECK(runtime::load_held_back_objects(*scene, {ids[1]}) == 1);
    const std::vector<runtime::node*>& children = scene->root.children();
    REQUIRE(children.size() == 4u);
    CHECK(children[0] == &path_node);
    CHECK(children[1]->object_id() == ids[0]);
    CHECK(children[2]->object_id() == ids[1]);
    CHECK(children[3]->object_id() == ids[2]);

    // The bench's file is not rewritten by the next save.
    age_object_files(path);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK_FALSE(
        rewritten_object_files(path).contains(ids[1].to_string() + std::string{assets::scene_object_extension}));
}

TEST_CASE("scene serializer: a held-back object loads in with every top-level node of its file")
{
    tests::temporary_directory directory;
    const core::guid farm = *core::guid::parse("00000000000000000000000000000001");
    const core::guid mill = *core::guid::parse("00000000000000000000000000000002");
    const auto object_text = [](const core::guid& id, int order, const std::string& nodes)
    {
        return R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + id.to_string() +
               R"(", "order": )" + std::to_string(order) + R"(, "nodes": [)" + nodes + "]}";
    };
    // The farm's file has a barn beside it at its top level, which a whole load leaves behind it.
    const std::filesystem::path path = directory.write_file(
        "valley.scene.json", R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    directory.write_file("valley.objects/" + object_file_of(farm),
                         object_text(farm,
                                     1,
                                     R"({"id": 1, "name": "farm", "parent": null},
                                        {"id": 2, "name": "hen", "parent": 1},
                                        {"id": 3, "name": "barn", "parent": null})"));
    directory.write_file("valley.objects/" + object_file_of(mill),
                         object_text(mill, 2, R"({"id": 1, "name": "mill", "parent": null})"));
    const std::vector<std::string> whole{"farm", "barn", "mill"};

    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {farm, mill}, true);
    REQUIRE(scene != nullptr);
    CHECK(top_level_names(*scene) == whole);

    scene = runtime::load_scene_objects(loaded.scenes, path, {mill}, true);
    REQUIRE(scene != nullptr);
    CHECK(runtime::load_held_back_objects(*scene, {farm}) == 1);
    scene->apply_deferred();
    CHECK(top_level_names(*scene) == whole);
    CHECK(scene->node_count() == 4);

    // Saved, the barn is an object of its own.
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 3);
    runtime::scene* again = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(again != nullptr);
    CHECK(top_level_names(*again) == whole);
}

TEST_CASE("scene serializer: a partly loaded scene keeps an object file that names no object")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    // A merge left its conflict markers above the mill's GUID.
    const std::string mill_file = object_file_of(ids[1]);
    const std::string conflict = "<<<<<<< ours\n" + object_files(path).at(mill_file);
    directory.write_file("valley.objects/" + mill_file, conflict);

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[2]});
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 3);
    CHECK(object_files(path).at(mill_file) == conflict);

    // A save as takes it along.
    const std::filesystem::path copy = directory.path() / "copy" / "valley.scene.json";
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK(object_files(copy) == object_files(path));
}

TEST_CASE("scene serializer: a partly loaded scene keeps the files it could not read, with nothing held back too")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    // Asked for the farm alone, or for the mill too, in whose file a merge left its conflict markers.
    for (const std::size_t asked : {1, 2})
    {
        tests::temporary_directory directory;
        const std::filesystem::path path = directory.path() / "valley.scene.json";
        const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
        const std::string mill = object_file_of(ids[1]);
        const std::string text = object_files(path).at(mill);
        directory.write_file("valley.objects/" + mill, "<<<<<<< ours\n" + text);
        const std::set<core::guid> chosen(ids.begin(), ids.begin() + static_cast<std::ptrdiff_t>(asked));
        scenes_fixture loaded;
        runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, chosen, true);
        REQUIRE(scene != nullptr);
        CHECK(scene->held_back_objects().empty());
        REQUIRE(runtime::save_scene(*scene, path));
        CHECK(object_files(path).size() == 2);

        // The merge resolved, the mill's file names an object the scene has never had.
        directory.write_file("valley.objects/" + mill, text);
        REQUIRE(runtime::save_scene(*scene, path));
        CHECK(object_files(path).size() == 2);
        CHECK(object_files(path).at(mill) == text);
    }
}

TEST_CASE("scene serializer: a partly loaded scene deletes the files of the objects removed from it alone")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::map<std::string, std::string> before = object_files(path);
    const std::string mill = object_file_of(ids[1]);
    const std::string well = object_file_of(ids[2]);
    std::filesystem::remove(assets::scene_objects_directory(path) / mill);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);

    // The mill comes in from another person after the load. It stays with the well held back, and with it loaded.
    directory.write_file("valley.objects/" + mill, before.at(mill));
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[2]}) == 1);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);

    // The well, unloaded, loaded again and then removed, takes its file with it.
    REQUIRE(runtime::hold_back_objects(*scene, {ids[2]}) == 1);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[2]}) == 1);
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK_FALSE(object_files(path).contains(well));
    CHECK(object_files(path).at(mill) == before.at(mill));

    // Brought back by another person, the well is not the scene's any more.
    directory.write_file("valley.objects/" + well, before.at(well));
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);
}

TEST_CASE("scene serializer: a scene knows its files however the path to them is spelled")
{
    tests::temporary_directory directory;
    const faulty_mount mount{directory.path()};
    const std::filesystem::path path{"valley.scene.json"};
    const std::filesystem::path on_disk = directory.path() / path;
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1]}, true);
    REQUIRE(scene != nullptr);
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, on_disk));
    CHECK(object_files(on_disk).size() == 2);
    CHECK_FALSE(object_files(on_disk).contains(object_file_of(ids[1])));
    CHECK(scene->own_files().size() == 1);
}

TEST_CASE("scene serializer: a listing that comes back empty costs a partly loaded scene no file")
{
    tests::temporary_directory directory;
    const faulty_mount mount{directory.path()};
    const std::filesystem::path path{"valley.scene.json"};
    const std::filesystem::path on_disk = directory.path() / path;
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::map<std::string, std::string> before = object_files(on_disk);
    REQUIRE(before.size() == 3);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    // At the save, no file is found for the objects held back, so nothing is written.
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    scene->root.children()[0]->transform.set_position(core::math::vec3{4.0f, 0.0f, 0.0f});
    mount.files->lists_nothing = true;
    CHECK_FALSE(runtime::save_scene(*scene, path));
    CHECK(object_files(on_disk) == before);
    mount.files->lists_nothing = false;
    CHECK(runtime::save_scene(*scene, path));
    CHECK(object_files(on_disk).size() == 3);

    // At the load, the scene comes up empty and knows none of the files.
    mount.files->lists_nothing = true;
    scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    CHECK(scene->node_count() == 0);
    mount.files->lists_nothing = false;
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(on_disk).size() == 3);
}

TEST_CASE("scene serializer: a partly loaded scene does not replace another scene")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::filesystem::path other = directory.path() / "town.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    // The town is of the whole form, of the split form, or has lost its scene file.
    for (const int town : {0, 1, 2})
    {
        std::filesystem::remove_all(assets::scene_objects_directory(other));
        {
            scene_fixture original;
            original.scene.create_node(core::string_id{"inn"});
            original.scene.create_node(core::string_id{"mill"}).set_object_id(ids[1]);
            REQUIRE(runtime::save_scene(
                original.scene, other, town == 0 ? runtime::scene_layout::whole : runtime::scene_layout::split));
        }
        if (town == 2)
        {
            std::filesystem::remove(other);
        }
        const auto text_of = [&other]
        { return std::filesystem::exists(other) ? tests::read_file(other) : std::string{}; };
        const std::string text = text_of();
        const std::map<std::string, std::string> objects =
            town == 0 ? std::map<std::string, std::string>{} : object_files(other);

        scenes_fixture loaded;
        runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
        REQUIRE(scene != nullptr);
        CHECK_FALSE(runtime::save_scene(*scene, other));
        CHECK(text_of() == text);
        CHECK(std::filesystem::exists(assets::scene_objects_directory(other)) == (town != 0));
        if (town != 0)
        {
            CHECK(object_files(other) == objects);
        }

        // Loaded in full, it does, as if the first save had not been tried.
        REQUIRE(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 2);
        REQUIRE(runtime::save_scene(*scene, other));
        CHECK(object_files(other) == object_files(path));
        // Having saved there, it goes on doing so with objects held back.
        REQUIRE(runtime::hold_back_objects(*scene, {ids[1]}) == 1);
        scene->apply_deferred();
        CHECK(runtime::save_scene(*scene, other));
        CHECK(object_files(other) == object_files(path));
    }
}

TEST_CASE("scene serializer: a save as of a partly loaded scene that failed can be tried again")
{
    tests::temporary_directory directory;
    const faulty_mount mount{directory.path()};
    const std::filesystem::path path{"valley.scene.json"};
    const std::filesystem::path copy{"copy/valley.scene.json"};
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    // The farm's file cannot be written, or the scene file cannot, after the others were.
    for (const std::string& locked : {"copy/valley.objects/" + object_file_of(ids[0]), copy.generic_string()})
    {
        std::filesystem::remove_all(directory.path() / "copy");
        scenes_fixture loaded;
        runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
        REQUIRE(scene != nullptr);
        runtime::node& shed = scene->create_node(core::string_id{"shed"});
        mount.files->locked = locked;
        CHECK_FALSE(runtime::save_scene(*scene, copy));
        CHECK_FALSE(std::filesystem::exists(directory.path() / copy));
        mount.files->locked.clear();
        scene->destroy_node(shed);
        scene->apply_deferred();
        REQUIRE(runtime::save_scene(*scene, copy));
        CHECK(object_files(directory.path() / copy) == object_files(directory.path() / path));
    }

    // One that made nothing there leaves the path as any other, where a scene saved since is not replaced.
    std::filesystem::remove_all(directory.path() / "copy");
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    mount.files->lists_nothing = true;
    CHECK_FALSE(runtime::save_scene(*scene, copy));
    mount.files->lists_nothing = false;
    save_split_scene(copy, {"inn"});
    CHECK_FALSE(runtime::save_scene(*scene, copy));
    CHECK(object_files(directory.path() / copy).size() == 1);
}

TEST_CASE("scene serializer: an object removed after a save as goes from the first file as well")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::filesystem::path copy = directory.path() / "copy" / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    REQUIRE(runtime::save_scene(*scene, copy));
    scene->set_source_path(copy);

    // The mill, which the scene only ever held back in its first file, is loaded from the copy and removed.
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[1]}) == 1);
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK_FALSE(object_files(copy).contains(object_file_of(ids[1])));
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == object_files(copy));
    CHECK(object_files(path).size() == 2);
}

TEST_CASE("scene serializer: a partly loaded scene is saved after another person deletes an object it holds back")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1]}, true);
    REQUIRE(scene != nullptr);
    scene->root.children()[0]->transform.set_position(core::math::vec3{4.0f, 0.0f, 0.0f});
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    const std::string farm = object_file_of(ids[0]);
    const std::string before = object_files(path).at(farm);
    std::filesystem::remove(assets::scene_objects_directory(path) / object_file_of(ids[2]));
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 1);
    CHECK(object_files(path).at(farm) != before);

    // A copy would lack the well without a word, so none is made.
    const std::filesystem::path copy = directory.path() / "copy" / "valley.scene.json";
    CHECK_FALSE(runtime::save_scene(*scene, copy));
    CHECK_FALSE(std::filesystem::exists(copy));
}

TEST_CASE("scene serializer: a held-back object whose file was renamed over a loaded one's is not lost")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::filesystem::path objects = assets::scene_objects_directory(path);
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::map<std::string, std::string> before = object_files(path);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    std::filesystem::rename(objects / object_file_of(ids[1]), objects / object_file_of(ids[0]));
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);
}

TEST_CASE("scene serializer: a partly loaded scene is not saved over the whole form another program gave it")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::map<std::string, std::string> before = object_files(path);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1]}, true);
    REQUIRE(scene != nullptr);
    scene->root.children()[0]->transform.set_position(core::math::vec3{4.0f, 0.0f, 0.0f});
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    const std::string split = tests::read_file(path);
    const std::string whole = R"({"format": "alphaengine.scene", "version": 4, "nodes": []})";
    directory.write_file("valley.scene.json", whole);
    CHECK_FALSE(runtime::save_scene(*scene, path));
    CHECK(tests::read_file(path) == whole);
    CHECK(object_files(path) == before);

    directory.write_file("valley.scene.json", split);
    CHECK(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 2);
}

TEST_CASE("scene serializer: a second save of a copy keeps the later of a held-back object's two files")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::filesystem::path copy = directory.path() / "copy" / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::string mill = object_file_of(ids[1]);
    const std::string well = object_file_of(ids[2]);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1]}, true);
    REQUIRE(scene != nullptr);

    // Moved, saved to the copy alone and unloaded, the mill is newest in the copy.
    scene->root.children()[1]->transform.set_position(core::math::vec3{7.0f, 0.0f, 0.0f});
    REQUIRE(runtime::save_scene(*scene, copy));
    const std::string moved = object_files(copy).at(mill);
    REQUIRE(moved != object_files(path).at(mill));
    REQUIRE(runtime::hold_back_objects(*scene, {ids[1]}) == 1);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK(object_files(copy).at(mill) == moved);

    // Loaded from the scene's own file, moved again and saved there, it is newest there, and the copy gets that.
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[1]}) == 1);
    scene->root.children()[1]->transform.set_position(core::math::vec3{9.0f, 0.0f, 0.0f});
    REQUIRE(runtime::save_scene(*scene, path));
    REQUIRE(runtime::hold_back_objects(*scene, {ids[1]}) == 1);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK(object_files(copy) == object_files(path));

    // The well, only ever copied there, goes from the copy once its node is removed.
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[2]}) == 1);
    scene->destroy_node(*scene->root.children()[1]);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK_FALSE(object_files(copy).contains(well));
    CHECK(object_files(copy).size() == 2);
    CHECK(object_files(path).contains(well));
}

TEST_CASE("scene serializer: a held-back object's newer file replaces one of another name in a copy")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::filesystem::path copy = directory.path() / "copy" / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::filesystem::path mill = object_file_of(ids[1]);
    const std::filesystem::path renamed = "mill.object.json";
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1]}, true);
    REQUIRE(scene != nullptr);
    REQUIRE(runtime::save_scene(*scene, copy));

    // Moved, saved to the scene's own file alone and renamed there, the mill is unloaded.
    scene->root.children()[1]->transform.set_position(core::math::vec3{9.0f, 0.0f, 0.0f});
    REQUIRE(runtime::save_scene(*scene, path));
    std::filesystem::rename(assets::scene_objects_directory(path) / mill,
                            assets::scene_objects_directory(path) / renamed);
    REQUIRE(runtime::hold_back_objects(*scene, {ids[1]}) == 1);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, copy));
    CHECK(object_files(copy) == object_files(path));

    // Loaded from the copy and saved there, its file has its name again, and the scene's own file gets that back.
    scene->set_source_path(copy);
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[1]}) == 1);
    CHECK(scene->root.children()[1]->transform.get_position().x == 9.0f);
    scene->root.children()[1]->transform.set_position(core::math::vec3{12.0f, 0.0f, 0.0f});
    REQUIRE(runtime::save_scene(*scene, copy));
    REQUIRE(runtime::hold_back_objects(*scene, {ids[1]}) == 1);
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == object_files(copy));
    CHECK(object_files(path).contains(object_file_of(ids[1])));
}

TEST_CASE("scene serializer: an object asked for that cannot be built is held back, its file kept")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    // The mill's file is cut short below its header, and the well is an instance of a prefab that is not there, with a
    // node added under it.
    const std::string mill_file = object_file_of(ids[1]);
    const std::string mill_text = object_files(path).at(mill_file);
    directory.write_file("valley.objects/" + mill_file, mill_text.substr(0, mill_text.find("\"nodes\"") + 12));
    directory.write_file("valley.objects/" + object_file_of(ids[2]),
                         R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + ids[2].to_string() +
                             R"(", "order": 3, "nodes": [
                                 {"id": 1, "name": "well", "parent": null, "prefab": "missing.prefab.json"},
                                 {"id": 2, "name": "bucket", "parent": 1}]})");
    const std::map<std::string, std::string> before = object_files(path);

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1], ids[2]}, true);
    REQUIRE(scene != nullptr);
    scene->apply_deferred();
    CHECK(top_level_names(*scene) == std::vector<std::string>{"farm"});
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[1], ids[2]});
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);

    // Asked for again, they stay held back.
    CHECK(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 0);
    scene->apply_deferred();
    CHECK(scene->node_count() == 1);
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[1], ids[2]});
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);
}

TEST_CASE("scene serializer: a save does not write over a held-back object under another object's name or GUID")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::map<std::string, std::string> before = object_files(path);
    // Each file has the next object's name.
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        directory.write_file("valley.objects/" + object_file_of(ids[(i + 1) % ids.size()]),
                             before.at(object_file_of(ids[i])));
    }

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    const std::map<core::guid, std::string> objects = objects_on_disk(path);
    REQUIRE(objects.size() == 3);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 3);
    CHECK(objects_on_disk(path) == objects);

    // A node that comes by the mill's GUID while the mill is held back is an object of its own.
    runtime::node& copy = scene->create_node(core::string_id{"copy"});
    copy.set_object_id(ids[1]);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(copy.object_id() != ids[1]);
    CHECK(object_files(path).size() == 4);
    CHECK(objects_on_disk(path).at(ids[1]) == objects.at(ids[1]));

    // Loaded in and saved, the mill and the well have files of their own names again.
    scene->destroy_node(copy);
    scene->apply_deferred();
    REQUIRE(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 2);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);
}

TEST_CASE("scene serializer: a held-back object's file that has lost its GUID is not written over")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::string mill = object_file_of(ids[1]);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    const std::string conflict = "<<<<<<< ours\n" + object_files(path).at(mill);
    directory.write_file("valley.objects/" + mill, conflict);
    runtime::node& copy = scene->create_node(core::string_id{"copy"});
    copy.set_object_id(ids[1]);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(copy.object_id() != ids[1]);
    CHECK(object_files(path).size() == 4);
    CHECK(object_files(path).at(mill) == conflict);
}

TEST_CASE("scene serializer: a write that fails loses no held-back object that has another's name")
{
    // Each file has the next object's name, and the one named after the farm, the mill or the well cannot be written.
    for (const std::size_t locked : {0, 1, 2})
    {
        // The objects' GUIDs, and so the order their files are listed in, differ from run to run.
        for (int run = 0; run < 8; ++run)
        {
            tests::temporary_directory directory;
            const faulty_mount mount{directory.path()};
            const std::filesystem::path path{"valley.scene.json"};
            const std::filesystem::path on_disk = directory.path() / path;
            const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
            const std::map<std::string, std::string> before = object_files(on_disk);
            for (std::size_t i = 0; i < ids.size(); ++i)
            {
                directory.write_file("valley.objects/" + object_file_of(ids[(i + 1) % ids.size()]),
                                     before.at(object_file_of(ids[i])));
            }
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            scenes_fixture loaded;
            runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
            REQUIRE(scene != nullptr);
            mount.files->locked = object_file_of(ids[locked]);
            // The farm is saved under its own name, so only that file being locked fails the save.
            CHECK(runtime::save_scene(*scene, path) == (locked != 0));
            for (const std::size_t held : {1, 2})
            {
                CHECK(objects_on_disk(on_disk)[ids[held]].starts_with(before.at(object_file_of(ids[held]))));
            }

            // Once it can be written, each object is saved into a file of its own name.
            mount.files->locked.clear();
            REQUIRE(runtime::save_scene(*scene, path));
            REQUIRE(runtime::load_held_back_objects(*scene, {ids[1], ids[2]}) == 2);
            REQUIRE(runtime::save_scene(*scene, path));
            CHECK(object_files(on_disk) == before);
        }
    }
}

TEST_CASE("scene serializer: a save that fails part way knows the files it wrote")
{
    tests::temporary_directory directory;
    const faulty_mount mount{directory.path()};
    const std::filesystem::path path{"valley.scene.json"};
    const std::filesystem::path on_disk = directory.path() / path;
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    // The new shed's file is written, and then the scene file, which another program changed, cannot be.
    runtime::node& shed = scene->create_node(core::string_id{"shed"});
    directory.write_file("valley.scene.json", tests::read_file(on_disk) + "\n");
    mount.files->locked = "valley.scene.json";
    CHECK_FALSE(runtime::save_scene(*scene, path));
    const std::string shed_file = object_file_of(shed);
    REQUIRE(object_files(on_disk).contains(shed_file));

    // The shed removed, a save that fails deletes nothing and the next that does not deletes its file.
    scene->destroy_node(shed);
    scene->apply_deferred();
    CHECK_FALSE(runtime::save_scene(*scene, path));
    CHECK(object_files(on_disk).contains(shed_file));
    mount.files->locked.clear();
    CHECK(runtime::save_scene(*scene, path));
    CHECK_FALSE(object_files(on_disk).contains(shed_file));
    CHECK(object_files(on_disk).size() == 2);
}

TEST_CASE("scene serializer: unloading an object loses neither it nor an object moved below it")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill"});
    const std::map<std::string, std::string> before = object_files(path);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);

    // An object with no file in the scene's source yet, though a save elsewhere gave it a GUID, stays loaded.
    runtime::node& well = scene->create_node(core::string_id{"well"});
    REQUIRE(runtime::save_scene(*scene, directory.path() / "copy" / "valley.scene.json"));
    REQUIRE_FALSE(well.object_id().is_nil());
    CHECK(runtime::hold_back_objects(*scene, {well.object_id()}) == 0);
    CHECK(scene->held_back_objects().empty());
    CHECK_FALSE(well.is_destroy_pending());
    scene->destroy_node(well);
    scene->apply_deferred();

    // The mill, moved below the farm and not saved there, is in its own file still, and so is held back too.
    runtime::node* farm = scene->root.children()[0];
    farm->add(*scene->root.children()[1]);
    CHECK(runtime::hold_back_objects(*scene, {ids[0]}) == 1);
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[0], ids[1]});
    scene->apply_deferred();
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path) == before);

    // Saved there, it is the farm's alone, and comes back with it.
    CHECK(runtime::load_held_back_objects(*scene, {ids[0], ids[1]}) == 2);
    farm = scene->root.children()[0];
    farm->add(*scene->root.children()[1]);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(object_files(path).size() == 1);
    CHECK(runtime::hold_back_objects(*scene, {ids[0]}) == 1);
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[0]});
    scene->apply_deferred();
    CHECK(runtime::load_held_back_objects(*scene, {ids[0]}) == 1);
    CHECK(top_level_names(*scene) == std::vector<std::string>{"farm"});
    CHECK(scene->node_count() == 2);
}

TEST_CASE("scene serializer: an object that its file cannot give back stays loaded")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    const std::string mill = object_file_of(ids[1]);
    const std::string prefab =
        R"({"format": "alphaengine.scene", "version": 4, "nodes": [{"id": 1, "name": "well", "parent": null}]})";
    const std::filesystem::path prefab_file = directory.write_file("well.prefab.json", prefab);
    directory.write_file("valley.objects/" + object_file_of(ids[2]),
                         R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + ids[2].to_string() +
                             R"(", "order": 3, "nodes": [{"id": 1, "name": "well", "parent": null, "prefab": ")" +
                             core::os::generic_path_to_utf8(prefab_file) + R"("}]})");
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(scene != nullptr);
    REQUIRE(scene->node_count() == 3);

    // The mill's file is cut short below its header, as by a disk that filled up, and the well's prefab is gone.
    const std::string text = object_files(path).at(mill);
    directory.write_file("valley.objects/" + mill, text.substr(0, text.find("\"nodes\"") + 12));
    std::filesystem::remove(prefab_file);
    CHECK(runtime::hold_back_objects(*scene, {ids[0], ids[1], ids[2]}) == 1);
    scene->apply_deferred();
    CHECK(scene->held_back_objects() == std::set<core::guid>{ids[0]});
    CHECK(top_level_names(*scene) == std::vector<std::string>{"mill", "well"});

    // Moved below the well and not saved there, the mill, which only its own broken file has, keeps the well loaded.
    directory.write_file("well.prefab.json", prefab);
    scene->root.children()[1]->add(*scene->root.children()[0]);
    CHECK(runtime::hold_back_objects(*scene, {ids[2]}) == 0);

    // Saved, both can go and come back.
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(runtime::hold_back_objects(*scene, {ids[2]}) == 1);
    scene->apply_deferred();
    CHECK(scene->node_count() == 0);
    CHECK(runtime::load_held_back_objects(*scene, {ids[0], ids[2]}) == 2);
    CHECK(scene->node_count() == 3);
}

TEST_CASE("scene serializer: a save as that cannot take a held-back object's file leaves no other behind")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well"});
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    // A directory stands where the last file to be copied goes.
    const std::filesystem::path copy = directory.path() / "copy" / "valley.scene.json";
    const std::string last = object_file_of(std::max(ids[1], ids[2]));
    std::filesystem::create_directories(assets::scene_objects_directory(copy) / last);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_FALSE(runtime::save_scene(*scene, copy));
    CHECK_FALSE(std::filesystem::exists(copy));
    CHECK_FALSE(
        std::filesystem::exists(assets::scene_objects_directory(copy) / object_file_of(std::min(ids[1], ids[2]))));
    // With the directory gone, the save works.
    std::filesystem::remove(assets::scene_objects_directory(copy) / last);
    CHECK(runtime::save_scene(*scene, copy));
    CHECK(object_files(copy) == object_files(path));
}

TEST_CASE("scene serializer: new objects are ordered beside the objects a scene holds back")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "valley.scene.json";
    const std::vector<core::guid> ids = save_split_scene(path, {"farm", "mill", "well", "barn"});
    const std::map<std::string, std::string> before = object_files(path);
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[2]}, true);
    REQUIRE(scene != nullptr);
    // One first, one between the farm and the well, where the mill is held back, and one last.
    scene->root.insert(scene->create_node(core::string_id{"gate"}), 0);
    scene->root.insert(scene->create_node(core::string_id{"shed"}), 2);
    scene->create_node(core::string_id{"pond"});
    REQUIRE(top_level_names(*scene) == std::vector<std::string>{"gate", "farm", "shed", "well", "pond"});
    REQUIRE(runtime::save_scene(*scene, path));
    const std::map<std::string, std::string> after = object_files(path);
    for (const auto& [name, text] : before)
    {
        CHECK(after.at(name) == text);
    }

    const std::vector<std::string> whole{"gate", "farm", "shed", "mill", "well", "barn", "pond"};
    CHECK(runtime::load_held_back_objects(*scene, {ids[1], ids[3]}) == 2);
    CHECK(top_level_names(*scene) == whole);
    age_object_files(path);
    REQUIRE(runtime::save_scene(*scene, path));
    CHECK(rewritten_object_files(path).empty());
    runtime::scene* again = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(again != nullptr);
    CHECK(top_level_names(*again) == whole);
}

TEST_CASE("scene serializer: objects numbered afresh keep their places among the objects held back")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.write_file(
        "valley.scene.json", R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    // The farm and the mill share an order, as two branches that each add an object leave them, so no order puts an
    // object between them.
    const std::vector<std::pair<std::string, double>> objects{
        {"farm", 1.0}, {"mill", 1.0}, {"well", 1.5}, {"barn", 9.0}, {"pond", 10.0}};
    std::vector<core::guid> ids;
    for (std::size_t i = 0; i < objects.size(); ++i)
    {
        ids.push_back(*core::guid::parse("0000000000000000000000000000000" + std::to_string(i + 1)));
        directory.write_file("valley.objects/" + object_file_of(ids.back()),
                             R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" +
                                 ids.back().to_string() + R"(", "order": )" + std::to_string(objects[i].second) +
                                 R"(, "nodes": [{"id": 1, "name": ")" + objects[i].first + R"(", "parent": null}]})");
    }
    const std::map<std::string, std::string> before = object_files(path);
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0], ids[1], ids[3]}, true);
    REQUIRE(scene != nullptr);
    scene->root.insert(scene->create_node(core::string_id{"shed"}), 1);
    REQUIRE(runtime::save_scene(*scene, path));
    for (const std::size_t held : {2, 4})
    {
        CHECK(object_files(path).at(object_file_of(ids[held])) == before.at(object_file_of(ids[held])));
    }
    runtime::scene* again = runtime::load_scene(loaded.scenes, path, true);
    REQUIRE(again != nullptr);
    CHECK(top_level_names(*again) == std::vector<std::string>{"farm", "shed", "mill", "well", "barn", "pond"});
}

TEST_CASE("scene serializer: a scene that holds objects back is not baked")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "cave.scene.json";
    std::vector<core::guid> ids;
    {
        scene_fixture original;
        original.scene.create_node(core::string_id{"rock"});
        original.scene.create_node(core::string_id{"pool"});
        REQUIRE(runtime::save_scene(original.scene, path, runtime::scene_layout::split));
        for (runtime::node* top : original.scene.root.children())
        {
            ids.push_back(top->object_id());
        }
    }
    const std::map<std::string, std::string> before = object_files(path);
    scenes_fixture loaded;
    runtime::scene* scene = runtime::load_scene_objects(loaded.scenes, path, {ids[0]}, true);
    REQUIRE(scene != nullptr);
    std::string error;
    CHECK_FALSE(runtime::write_baked_lightmaps(*scene, path, error, false, {}));
    CHECK(error.find("1 of its objects held back") != std::string::npos);
    std::optional<runtime::lighting_bake_result> baked =
        runtime::bake_lighting(*scene, runtime::lighting_bake_options{}, error);
    CHECK_FALSE(baked.has_value());
    CHECK(error.find("1 of its objects held back") != std::string::npos);
    CHECK(object_files(path) == before);
}

TEST_CASE("scene serializer: two branches that add and edit different objects of a split scene merge cleanly")
{
#ifdef _WIN32
    const std::string quiet_output = " > NUL 2>&1";
#else
    const std::string quiet_output = " > /dev/null 2>&1";
#endif
    if (std::system(("git --version" + quiet_output).c_str()) != 0)
    {
        MESSAGE("git is not installed; the merge is not tried");
        return;
    }
    tests::temporary_directory directory;
    const std::filesystem::path repository = directory.path() / "repository";
    const std::filesystem::path path = repository / "level.scene.json";
    const auto git = [&](const std::string& arguments)
    {
        const std::string command = "git -C \"" + core::os::path_to_utf8(repository) +
                                    "\" -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false "
                                    "-c core.autocrlf=false " +
                                    arguments + quiet_output;
        return std::system(command.c_str());
    };

    scenes_fixture fixture;
    {
        runtime::scene& scene = fixture.scenes.load(core::string_id{"level"}, runtime::load_mode::additive);
        scene.create_node(core::string_id{"house"});
        scene.create_node(core::string_id{"well"});
        REQUIRE(runtime::save_scene(scene, path, runtime::scene_layout::split));
    }
    REQUIRE(git("init -q") == 0);
    REQUIRE(git("symbolic-ref HEAD refs/heads/base") == 0);
    REQUIRE(git("add -A") == 0);
    REQUIRE(git("commit -q -m base") == 0);

    // Each branch adds a node at the end and moves a different one.
    const auto edit = [&](const std::string& branch, const char* moved, const char* added, float x)
    {
        REQUIRE(git("checkout -q -b " + branch + " base") == 0);
        runtime::scene* scene = runtime::load_scene(fixture.scenes, path, true);
        REQUIRE(scene != nullptr);
        runtime::node* target = scene->find(core::string_id{moved});
        REQUIRE(target != nullptr);
        target->transform.set_position(core::math::vec3{x, 0.0f, 0.0f});
        scene->create_node(core::string_id{added});
        REQUIRE(runtime::save_scene(*scene, path));
        REQUIRE(git("add -A") == 0);
        REQUIRE(git("commit -q -m " + branch) == 0);
    };
    edit("left", "house", "barn", 1.0f);
    edit("right", "well", "mill", 2.0f);

    REQUIRE(git("checkout -q left") == 0);
    CHECK(git("merge -q --no-edit right") == 0);

    runtime::scene* merged = runtime::load_scene(fixture.scenes, path, true);
    REQUIRE(merged != nullptr);
    CHECK(merged->node_count() == 4);
    REQUIRE(merged->find(core::string_id{"house"}) != nullptr);
    REQUIRE(merged->find(core::string_id{"well"}) != nullptr);
    CHECK(merged->find(core::string_id{"barn"}) != nullptr);
    CHECK(merged->find(core::string_id{"mill"}) != nullptr);
    CHECK(merged->find(core::string_id{"house"})->transform.get_position().x == 1.0f);
    CHECK(merged->find(core::string_id{"well"})->transform.get_position().x == 2.0f);

    // Saving the merged scene changes nothing: the two added objects' tied orders stand, broken by GUID.
    REQUIRE(runtime::save_scene(*merged, path));
    CHECK(git("diff --quiet") == 0);
}

TEST_CASE("scene serializer: an object of a world loaded in part, moved and saved, is partitioned into its new cell")
{
    tests::temporary_directory directory;
    const auto object_text = [](const std::string& id, int order, const std::string& name, double x)
    {
        return R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + id + R"(", "order": )" +
               std::to_string(order) + R"(, "nodes": [{"id": 1, "name": ")" + name +
               R"(", "parent": null, "active": true, "transform": {"position": [)" + std::to_string(x) +
               R"(, 5, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}, "components": [{"type": "world_object", "fields": {"grid": "props"}}]}]})";
    };
    const std::string crate = "abcdef00000000000000000000000001";
    const std::string barrel = "abcdef00000000000000000000000002";
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    directory.write_file("world/objects.objects/" + crate + ".object.json", object_text(crate, 1, "crate", 5.0));
    directory.write_file("world/objects.objects/" + barrel + ".object.json", object_text(barrel, 2, "barrel", 15.0));
    assets::world_layout layout;
    layout.objects = "world/objects.scene.json";
    layout.grids = {{.name = "props", .cell_size = 10.0f, .loading_range = 30.0f}};
    directory.write_file("world/main.world.json", assets::to_json(layout));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);
    std::optional<assets::world_object_cells> cells =
        assets::read_world_object_cells(directory.path(), "world/main.world.json", &error);
    REQUIRE_MESSAGE(cells.has_value(), error);
    const core::guid crate_id = *core::guid::parse(crate);
    const core::guid barrel_id = *core::guid::parse(barrel);
    CHECK(cells->cells.at("props_0_0") == std::set<core::guid>{crate_id});

    // The editor loads the crate's cell alone and moves the crate over the border into the barrel's.
    scenes_fixture loaded;
    runtime::scene* scene =
        runtime::load_scene_objects(loaded.scenes, directory.path() / "world/objects.scene.json", {crate_id}, true);
    REQUIRE(scene != nullptr);
    REQUIRE(scene->node_count() == 1);
    scene->root.children().front()->transform.set_position(core::math::vec3{12.0f, 5.0f, 0.0f});
    REQUIRE(runtime::save_scene(*scene, scene->source_path()));
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);

    cells = assets::read_world_object_cells(directory.path(), "world/main.world.json", &error);
    REQUIRE_MESSAGE(cells.has_value(), error);
    CHECK_FALSE(cells->cells.contains("props_0_0"));
    CHECK(cells->cells.at("props_1_0") == std::set<core::guid>{crate_id, barrel_id});
}
