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
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A component that names assets the way the engine's do, with asset-reference fields, plus a plain string
    // that happens to spell a path.
    struct asset_user_component
    {
        std::string texture;
        std::string mesh;
        std::string prefab;
        std::string note;
    };

    // A content root on disk with an asset database over it, mounted as the VFS root for the test's length, and a
    // scene manager whose services carry the database.
    struct content_fixture
    {
        content_fixture()
        {
            directory.write_file("textures/brick.png", "brick pixels");
            directory.write_file("models/duck.glb", "duck bytes");
            directory.write_file("prefabs/crate.prefab.json", "crate prefab");
            REQUIRE(core::default_vfs().mount_count() == 0);
            core::default_vfs().mount_directory(directory.path());
            rescan();
            services.asset_database = &database;
            scenes.init();
        }

        ~content_fixture()
        {
            scenes.quit();
            core::default_vfs().unmount_all();
        }

        content_fixture(const content_fixture&) = delete;
        content_fixture& operator=(const content_fixture&) = delete;

        void rescan()
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            database.scan();
        }

        // Moves @p from to @p to under the content root, without its meta file.
        void move_without_meta(const std::string& from, const std::string& to) const
        {
            const std::filesystem::path target = directory.path() / to;
            std::filesystem::create_directories(target.parent_path());
            std::filesystem::rename(directory.path() / from, target);
        }

        core::guid guid_of(const std::string& path) const
        {
            return database.guid_of(path).value();
        }

        tests::temporary_directory directory;
        assets::asset_database database{directory.path()};
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };

    // Builds a node using every asset under the fixture's root in @p scene.
    void add_user(runtime::scene& scene)
    {
        runtime::node& node = scene.create_node("user");
        node.add_component(asset_user_component{.texture = "textures/brick.png",
                                                .mesh = "gltf:models/duck.glb#mesh0/prim0",
                                                .prefab = "prefabs/crate.prefab.json",
                                                .note = "textures/brick.png"});
    }

    // The asset_user_component fields of the first node of @p document, as JSON.
    nlohmann::json user_fields(const runtime::scene_document& document)
    {
        const nlohmann::json json = nlohmann::json::parse(document.to_string());
        return json["nodes"][0]["components"][0]["fields"];
    }

    // The asset_user_component on the single top-level node of @p scene.
    const asset_user_component& loaded_user(runtime::scene& scene)
    {
        REQUIRE(scene.root.children().size() == 1);
        const auto* user = scene.root.children().front()->get_component<asset_user_component>();
        REQUIRE(user != nullptr);
        return *user;
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<asset_user_component>("test_asset_user")
        .field("texture", &asset_user_component::texture)
        .asset("texture")
        .field("mesh", &asset_user_component::mesh)
        .asset("mesh")
        .field("prefab", &asset_user_component::prefab)
        .asset("prefab")
        .field("note", &asset_user_component::note);
}

TEST_CASE("scene guid references: a reference's file part is found, looked up and retargeted")
{
    content_fixture content;
    CHECK(runtime::referenced_file("textures/brick.png") == "textures/brick.png");
    CHECK(runtime::referenced_file("gltf:models/duck.glb#mesh0/prim0") == "models/duck.glb");
    CHECK(runtime::referenced_file("sphere:64x128:position_uv_normal_tangent") ==
          "sphere:64x128:position_uv_normal_tangent");

    const core::guid duck = content.guid_of("models/duck.glb");
    CHECK(runtime::referenced_guid(content.database, "gltf:models/duck.glb#mesh0/prim0") == duck);
    CHECK(runtime::referenced_guid(content.database, "textures/brick.png") == content.guid_of("textures/brick.png"));
    CHECK_FALSE(runtime::referenced_guid(content.database, "sphere:64x128:position_uv_normal_tangent").has_value());
    CHECK_FALSE(runtime::referenced_guid(content.database, "textures/missing.png").has_value());

    content.move_without_meta("models/duck.glb", "models/animals/rubber_duck.glb");
    content.rescan();
    CHECK(runtime::retarget_reference(content.database, "gltf:models/duck.glb#mesh0/prim0", duck) ==
          "gltf:models/animals/rubber_duck.glb#mesh0/prim0");
    CHECK(runtime::retarget_reference(content.database, "models/duck.glb", duck) == "models/animals/rubber_duck.glb");
    CHECK(runtime::retarget_reference(content.database, "models/duck.glb", core::guid::generate()) ==
          "models/duck.glb");
}

TEST_CASE("scene guid references: a save writes the GUID of every referenced file the database knows")
{
    content_fixture content;
    runtime::scene& scene = content.scenes.load("level", runtime::load_mode::additive);
    add_user(scene);
    runtime::node& procedural = scene.create_node("procedural");
    procedural.add_component(
        asset_user_component{.texture = "textures/missing.png", .mesh = "sphere:64x128:position_uv_normal_tangent"});

    const runtime::scene_document document = runtime::save_scene(scene);
    const nlohmann::json json = nlohmann::json::parse(document.to_string());
    CHECK(json["version"] == 4);
    const nlohmann::json& user = json["nodes"][0]["components"][0]["fields"];
    CHECK(user["texture"] ==
          nlohmann::json{{"guid", content.guid_of("textures/brick.png").to_string()}, {"path", "textures/brick.png"}});
    CHECK(user["mesh"] == nlohmann::json{{"guid", content.guid_of("models/duck.glb").to_string()},
                                         {"path", "gltf:models/duck.glb#mesh0/prim0"}});
    CHECK(user["prefab"]["guid"] == content.guid_of("prefabs/crate.prefab.json").to_string());
    // A plain string field is never an asset reference, whatever it spells.
    CHECK(user["note"] == "textures/brick.png");
    // References the database has no file for stay paths.
    const nlohmann::json& other = json["nodes"][1]["components"][0]["fields"];
    CHECK(other["texture"] == "textures/missing.png");
    CHECK(other["mesh"] == "sphere:64x128:position_uv_normal_tangent");
}

TEST_CASE("scene guid references: renaming or moving a texture, a mesh or a prefab does not break a saved scene")
{
    content_fixture content;
    runtime::scene& original = content.scenes.load("level", runtime::load_mode::additive);
    add_user(original);
    const runtime::scene_document saved = runtime::save_scene(original);
    content.scenes.unload(original);
    content.scenes.apply_deferred();

    // Each asset is renamed or moved on disk without its meta, the way a file manager or a careless commit moves
    // it; the database finds each one again by its content.
    content.move_without_meta("textures/brick.png", "materials/walls/brick_wall.png");
    content.move_without_meta("models/duck.glb", "models/rubber_duck.glb");
    content.move_without_meta("prefabs/crate.prefab.json", "props/wooden_crate.prefab.json");
    content.rescan();

    runtime::scene& loaded = content.scenes.load("level", runtime::load_mode::additive);
    runtime::instantiate(saved, loaded.root);
    const asset_user_component& user = loaded_user(loaded);
    CHECK(user.texture == "materials/walls/brick_wall.png");
    CHECK(user.mesh == "gltf:models/rubber_duck.glb#mesh0/prim0");
    CHECK(user.prefab == "props/wooden_crate.prefab.json");
    CHECK(user.note == "textures/brick.png");

    // Saved again, the file records the new paths under the same GUIDs.
    const nlohmann::json fields = user_fields(runtime::save_scene(loaded));
    CHECK(fields["texture"]["guid"] == content.guid_of("materials/walls/brick_wall.png").to_string());
    CHECK(fields["texture"]["path"] == "materials/walls/brick_wall.png");
    CHECK(fields["mesh"]["path"] == "gltf:models/rubber_duck.glb#mesh0/prim0");
}

TEST_CASE("scene guid references: a live reference made before a rename saves with the GUID and loads at the new path")
{
    content_fixture content;
    runtime::scene& live = content.scenes.load("level", runtime::load_mode::additive);
    add_user(live);

    // The editor moves the files with their metas while the scene is loaded; its components still hold the old
    // paths.
    content.move_without_meta("textures/brick.png", "materials/brick.png");
    content.move_without_meta("textures/brick.png.meta", "materials/brick.png.meta");
    content.move_without_meta("models/duck.glb", "models/rubber_duck.glb");
    content.move_without_meta("models/duck.glb.meta", "models/rubber_duck.glb.meta");
    content.rescan();

    const runtime::scene_document saved = runtime::save_scene(live);
    const nlohmann::json fields = user_fields(saved);
    CHECK(fields["texture"]["guid"] == content.guid_of("materials/brick.png").to_string());
    CHECK(fields["mesh"]["guid"] == content.guid_of("models/rubber_duck.glb").to_string());

    runtime::scene& loaded = content.scenes.load("reloaded", runtime::load_mode::additive);
    runtime::instantiate(saved, loaded.root);
    const asset_user_component& user = loaded_user(loaded);
    CHECK(user.texture == "materials/brick.png");
    CHECK(user.mesh == "gltf:models/rubber_duck.glb#mesh0/prim0");
}

TEST_CASE("scene guid references: without the GUID in a database the saved path is used")
{
    content_fixture content;
    const std::string brick = content.guid_of("textures/brick.png").to_string();
    const std::string unknown = core::guid::generate().to_string();
    const std::string text = R"({"format": "alphaengine.scene", "version": 2, "nodes": [{"id": 1, "name": "user",
        "parent": null, "active": true,
        "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "test_asset_user", "fields": {
            "texture": {"guid": ")" +
                             unknown + R"(", "path": "textures/old.png"},
            "mesh": {"guid": ")" +
                             brick + R"(", "path": "textures/elsewhere.png"},
            "prefab": {"guid": ")" +
                             unknown + R"("}}}]}]})";
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text);
    REQUIRE(document.has_value());

    SUBCASE("with the database: a known GUID wins over the path, an unknown one falls back to it")
    {
        runtime::scene& scene = content.scenes.load("level", runtime::load_mode::additive);
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            runtime::instantiate(*document, scene.root);
        }
        const asset_user_component& user = loaded_user(scene);
        CHECK(user.texture == "textures/old.png");
        CHECK(user.mesh == "textures/brick.png");
        // A GUID alone that nothing resolves leaves the field unset.
        CHECK(user.prefab.empty());
    }
    SUBCASE("with no database (a scene no engine made): the saved path")
    {
        runtime::scene scene;
        scene.init();
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            runtime::instantiate(*document, scene.root);
        }
        const asset_user_component& user = loaded_user(scene);
        CHECK(user.texture == "textures/old.png");
        CHECK(user.mesh == "textures/elsewhere.png");
        CHECK(user.prefab.empty());
        // And a save with no database writes paths alone.
        const nlohmann::json fields = user_fields(runtime::save_scene(scene));
        CHECK(fields["mesh"] == "textures/elsewhere.png");
        scene.quit();
    }
}

TEST_CASE("scene guid references: a version 1 file migrates on load and saves as the current version with GUIDs")
{
    content_fixture content;
    constexpr const char* text = R"({"format": "alphaengine.scene", "version": 1, "nodes": [{"id": 1, "name": "user",
        "parent": null, "active": true,
        "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "test_asset_user", "fields": {
            "texture": "textures/brick.png", "mesh": "gltf:models/duck.glb#mesh0/prim0", "note": "kept"}}]}]})";
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text);
    REQUIRE(document.has_value());
    CHECK(document->source_version() == 1);
    CHECK(nlohmann::json::parse(document->to_string())["version"] == 4);
    CHECK(runtime::scene_document{}.source_version() == 4);

    runtime::scene& scene = content.scenes.load("level", runtime::load_mode::additive);
    runtime::instantiate(*document, scene.root);
    const asset_user_component& user = loaded_user(scene);
    CHECK(user.texture == "textures/brick.png");
    CHECK(user.mesh == "gltf:models/duck.glb#mesh0/prim0");
    CHECK(user.note == "kept");

    const runtime::scene_document resaved = runtime::save_scene(scene);
    CHECK(resaved.source_version() == 4);
    const nlohmann::json fields = user_fields(resaved);
    CHECK(fields["texture"]["guid"] == content.guid_of("textures/brick.png").to_string());
    CHECK(fields["mesh"]["guid"] == content.guid_of("models/duck.glb").to_string());
    CHECK(fields["note"] == "kept");
}

TEST_CASE("scene guid references: a scene file loads by GUID or by path, and by GUID after it was renamed")
{
    content_fixture content;
    runtime::scene& built = content.scenes.load("start", runtime::load_mode::additive);
    add_user(built);
    REQUIRE(runtime::save_scene(built, "scenes/start.scene.json"));
    content.scenes.unload(built);
    content.scenes.apply_deferred();
    content.rescan();
    const core::guid start = content.guid_of("scenes/start.scene.json");

    runtime::scene* by_path = runtime::load_scene_reference(content.scenes, "scenes/start.scene.json", true);
    REQUIRE(by_path != nullptr);
    CHECK(content.scenes.find(core::string_id{"start"}) == by_path);
    CHECK(by_path->source_path() == std::filesystem::path{"scenes/start.scene.json"});
    CHECK(loaded_user(*by_path).texture == "textures/brick.png");

    // Renamed without its meta, then loaded by the GUID a project's startup_scene holds: it replaces the scene of
    // the same name it loaded as before, and its own references follow the assets they name.
    content.move_without_meta("scenes/start.scene.json", "levels/first.scene.json");
    content.move_without_meta("textures/brick.png", "textures/red_brick.png");
    content.rescan();
    runtime::scene* by_guid = runtime::load_scene_reference(content.scenes, start.to_string(), true);
    REQUIRE(by_guid != nullptr);
    CHECK(content.scenes.find(core::string_id{"first"}) == by_guid);
    CHECK(by_guid->source_path() == std::filesystem::path{"levels/first.scene.json"});
    CHECK(loaded_user(*by_guid).texture == "textures/red_brick.png");

    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK(runtime::load_scene(content.scenes, core::guid::generate(), true) == nullptr);
        rendering_engine::render_world world;
        runtime::scene_manager no_engine{world};
        no_engine.init();
        CHECK(runtime::load_scene(no_engine, start, true) == nullptr);
        no_engine.quit();
    }
}
