// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/vfs/vfs.hpp>
#include <editor/asset_catalog.hpp>
#include <editor/asset_files.hpp>
#include <editor/import_settings.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A component naming a mesh and a texture the way the engine's do.
    struct workflow_user_component
    {
        std::string mesh;
        std::string texture;
    };

    // Source files outside the content root, a content root with an asset
    // database over it, mounted as the VFS root, and a scene manager whose
    // services carry the database.
    struct workflow_fixture
    {
        workflow_fixture()
        {
            sources.write_file("crate.gltf", "crate model");
            sources.write_file("crate.png", "crate pixels");
            content.write_file("models/.keep", "");
            content.write_file("textures/.keep", "");
            REQUIRE(core::default_vfs().mount_count() == 0);
            core::default_vfs().mount_directory(content.path());
            services.asset_database = &database;
            scenes.init();
        }

        ~workflow_fixture()
        {
            scenes.quit();
            core::default_vfs().unmount_all();
        }

        workflow_fixture(const workflow_fixture&) = delete;
        workflow_fixture& operator=(const workflow_fixture&) = delete;

        tests::temporary_directory sources;
        tests::temporary_directory content;
        assets::asset_database database{content.path()};
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_component<workflow_user_component>("test_workflow_user")
        .field("mesh", &workflow_user_component::mesh)
        .asset("mesh")
        .field("texture", &workflow_user_component::texture)
        .asset("texture");
}

TEST_CASE("asset workflow: a model and a texture are imported, configured, placed and renamed, and the scene keeps "
          "them")
{
    workflow_fixture fixture;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    std::string error;

    // Imported.
    std::string model;
    std::string texture;
    REQUIRE(editor::import_file(fixture.database, fixture.sources.path() / "crate.gltf", "models", model, error));
    REQUIRE(editor::import_file(fixture.database, fixture.sources.path() / "crate.png", "textures", texture, error));
    const core::guid model_id = fixture.database.guid_of(model).value();
    const core::guid texture_id = fixture.database.guid_of(texture).value();

    // Configured.
    nlohmann::json model_settings = editor::effective_import_settings("model", fixture.database.find(model)->settings);
    model_settings["scale"] = 2.0;
    REQUIRE(editor::write_import_settings(fixture.database, model, model_settings, error));
    nlohmann::json texture_settings =
        editor::effective_import_settings("texture", fixture.database.find(texture)->settings);
    texture_settings["color_space"] = "linear";
    REQUIRE(editor::write_import_settings(fixture.database, texture, texture_settings, error));

    // Placed: dropped on a component's fields, as the Inspector takes them.
    runtime::scene& level = fixture.scenes.load("level", runtime::load_mode::additive);
    runtime::node& node = level.create_node("crate");
    workflow_user_component user;
    user.mesh = editor::field_reference("mesh", model, "model").value();
    user.texture = editor::field_reference("texture", texture, "texture").value();
    node.add_component(user);

    // Renamed while the scene is loaded: the components still hold the old paths.
    REQUIRE(editor::move_asset(fixture.database, model, "models/wooden_crate.gltf", error));
    REQUIRE(editor::move_asset(fixture.database, "textures", "materials", error));
    CHECK(fixture.database.guid_of("models/wooden_crate.gltf") == model_id);
    CHECK(fixture.database.guid_of("materials/crate.png") == texture_id);
    CHECK(fixture.database.find("models/wooden_crate.gltf")->settings["scale"] == 2.0);
    CHECK(fixture.database.find("materials/crate.png")->settings["color_space"] == "linear");

    // Saved and loaded again: every reference names the renamed asset.
    const runtime::scene_document saved = runtime::save_scene(level);
    const nlohmann::json fields = nlohmann::json::parse(saved.to_string())["nodes"][0]["components"][0]["fields"];
    CHECK(fields["mesh"]["guid"] == model_id.to_string());
    CHECK(fields["texture"]["guid"] == texture_id.to_string());
    runtime::scene& reloaded = fixture.scenes.load("reloaded", runtime::load_mode::additive);
    runtime::instantiate(saved, reloaded.root);
    REQUIRE(reloaded.root.children().size() == 1);
    const auto* loaded = reloaded.root.children().front()->get_component<workflow_user_component>();
    REQUIRE(loaded != nullptr);
    CHECK(loaded->mesh == "gltf:models/wooden_crate.gltf#mesh0/prim0");
    CHECK(loaded->texture == "materials/crate.png");
}
