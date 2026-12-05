// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/lighting_bake.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A scene file whose crate lists a behaviour before its mesh, as a load
    // gathers them, a second node's mesh holding an earlier bake's page, and
    // a third node that has no mesh.
    constexpr const char* scene_text = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {"id": 7, "name": "crate", "parent": null, "active": true,
         "transform": {"position": [1, 2, 3], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [
             {"type": "lua_behavior", "fields": {"script": "scripts/turn.lua"}},
             {"type": "mesh", "fields": {"mesh": {"path": "gltf:models/crate.gltf#mesh0/prim0"}}}
         ]},
        {"id": 9, "name": "barrel", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [
             {"type": "mesh", "fields": {
                 "lightmap": {"path": "lightmaps/main_1.lightmap.ktx2"},
                 "lightmap_scale_offset": [0.5, 0.5, 0.5, 0.0]}}
         ]},
        {"id": 11, "name": "marker", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}
    ]
})";

    nlohmann::json read_json(const std::filesystem::path& file)
    {
        std::string text;
        REQUIRE(core::os::read_text_file(file, text));
        return nlohmann::json::parse(text);
    }

    const nlohmann::json& mesh_fields(const nlohmann::json& document, const std::string& name)
    {
        for (const nlohmann::json& entry : document["nodes"])
        {
            if (entry.value("name", std::string{}) != name)
            {
                continue;
            }
            for (const nlohmann::json& component : entry["components"])
            {
                if (component["type"] == "mesh")
                {
                    return component["fields"];
                }
            }
        }
        FAIL("no mesh on node " << name);
        static const nlohmann::json none;
        return none;
    }
} // namespace

TEST_CASE("lighting bake: the new lightmap fields go into the scene file by the mesh's type, and nothing else does")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("main.scene.json", scene_text);

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::scene scene;
    runtime::node& crate = scene.create_node(core::string_id{"crate"});
    crate.transform.set_position(core::math::vec3{9.0f, 9.0f, 9.0f});
    crate.add_component(runtime::mesh_component{});
    auto baked = std::make_shared<runtime::lightmap_asset>();
    baked->path = "lightmaps/main_0.lightmap.ktx2";
    crate.get_component<runtime::mesh_component>()->set_lightmap(baked);
    crate.get_component<runtime::mesh_component>()->set_lightmap_scale_offset(
        core::math::vec4{0.25f, 0.25f, 0.0f, 0.5f});
    runtime::node& barrel = scene.create_node(core::string_id{"barrel"});
    barrel.add_component(runtime::mesh_component{});
    scene.create_node(core::string_id{"marker"});

    std::string error;
    REQUIRE(runtime::write_baked_lightmaps(scene, file, error, true));
    CHECK(read_json(file) == nlohmann::json::parse(scene_text));

    REQUIRE(runtime::write_baked_lightmaps(scene, file, error));
    const nlohmann::json written = read_json(file);
    // The crate's mesh, second in the file, takes the new page; its pose,
    // moved since the load, does not reach the file.
    const nlohmann::json& crate_fields = mesh_fields(written, "crate");
    // Without an asset database the reference is its path alone.
    CHECK(crate_fields["lightmap"] == "lightmaps/main_0.lightmap.ktx2");
    CHECK(crate_fields["lightmap_scale_offset"][0] == 0.25);
    CHECK(crate_fields["mesh"]["path"] == "gltf:models/crate.gltf#mesh0/prim0");
    CHECK(written["nodes"][0]["transform"]["position"][0] == 1);
    CHECK(written["nodes"][0]["components"][0]["type"] == "lua_behavior");
    // The barrel lost its page of the earlier bake: an empty reference and
    // the whole-lightmap scale and offset.
    const nlohmann::json& barrel_fields = mesh_fields(written, "barrel");
    CHECK(barrel_fields["lightmap"] == "");
    CHECK(barrel_fields["lightmap_scale_offset"] == nlohmann::json::array({1.0, 1.0, 0.0, 0.0}));

    // A mesh on a node the file lacks is found before anything is written.
    scene.create_node(core::string_id{"spawned"}).add_component(runtime::mesh_component{});
    const nlohmann::json before = read_json(file);
    CHECK_FALSE(runtime::write_baked_lightmaps(scene, file, error, true));
    CHECK(error.find("spawned") != std::string::npos);
    CHECK(read_json(file) == before);
}

TEST_CASE("lighting bake: a mesh's model is found by its canonical key, under a relative content root too")
{
    tests::temporary_directory directory;
    directory.write_file("Models/Crate.gltf", "{}");
    const std::filesystem::path relative = std::filesystem::relative(directory.path());
    for (const std::filesystem::path& root : {directory.path(), relative})
    {
        REQUIRE(core::default_vfs().mount_count() == 0);
        core::default_vfs().mount_directory(root);
        assets::asset_database database{root};
        database.scan();
        const std::string key =
            "gltf:" + core::default_vfs().canonical_key(core::os::utf8_path(std::string{"Models/Crate.gltf"})) +
            "#mesh0/prim0";
        const assets::asset_record* record = runtime::find_model_record(database, key);
        const std::string wrong =
            "gltf:" + core::os::path_to_utf8(directory.path() / "Models/Other.gltf") + "#mesh0/prim0";
        const assets::asset_record* none = runtime::find_model_record(database, wrong);
        const assets::asset_record* not_a_model = runtime::find_model_record(database, "box:1,1,1");
        core::default_vfs().unmount_all();
        REQUIRE(record != nullptr);
        CHECK(record->path == "Models/Crate.gltf");
        CHECK(none == nullptr);
        CHECK(not_a_model == nullptr);
    }
}
