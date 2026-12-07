// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/lighting_bake.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/staged_files.hpp>
#include <tests/support/material_fixture.hpp>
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

    // A mesh on a node the file lacks is found before anything is written,
    // when the bake touches it; one it leaves alone does not matter.
    runtime::node& spawned = scene.create_node(core::string_id{"spawned"});
    spawned.add_component(runtime::mesh_component{});
    const nlohmann::json before = read_json(file);
    const std::vector<const runtime::node*> crate_only{&crate};
    CHECK(runtime::write_baked_lightmaps(scene, file, error, true, crate_only));
    const std::vector<const runtime::node*> with_spawned{&crate, &spawned};
    CHECK_FALSE(runtime::write_baked_lightmaps(scene, file, error, true, with_spawned));
    CHECK(error.find("spawned") != std::string::npos);
    CHECK(read_json(file) == before);
    CHECK_FALSE(std::filesystem::exists(directory.path() / "main.scene.json.new"));
}

TEST_CASE("lighting bake: a node is matched in the scene file as a save numbers it, and one a save leaves out fails")
{
    tests::temporary_directory directory;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    struct initialised_scene
    {
        initialised_scene()
        {
            scene.init();
        }
        ~initialised_scene()
        {
            scene.quit();
        }
        initialised_scene(const initialised_scene&) = delete;
        initialised_scene& operator=(const initialised_scene&) = delete;
        runtime::scene scene;
    };

    // A prefab room holding a lamp.
    const std::filesystem::path prefab = directory.path() / "room.prefab.json";
    {
        initialised_scene builder;
        runtime::node& room = builder.scene.create_node(core::string_id{"room"});
        builder.scene.create_node(core::string_id{"lamp"}, &room);
        REQUIRE(runtime::save_subtree(room).write(prefab));
    }

    // An instance of the room with a lamp of its own added under its root,
    // which a save numbers apart from the prefab's lamp, each lamp with a
    // shade below it, which a save drops below the prefab's; a box whose
    // destroy is pending ahead of the box that stays, each with a bulb
    // below it; and a detached node with a box below it. A node a save
    // leaves out shares its path of names with one it keeps.
    initialised_scene level;
    runtime::scene& scene = level.scene;
    runtime::node* room = runtime::instantiate_prefab(core::os::path_to_utf8(prefab), scene.root);
    REQUIRE(room != nullptr);
    REQUIRE(room->children().size() == 1);
    runtime::node& prefab_lamp = *room->children().front();
    runtime::node& dropped_shade = scene.create_node(core::string_id{"shade"}, &prefab_lamp);
    dropped_shade.add_component(runtime::mesh_component{});
    runtime::node& added_lamp = scene.create_node(core::string_id{"lamp"}, room);
    added_lamp.add_component(runtime::mesh_component{});
    runtime::node& shade = scene.create_node(core::string_id{"shade"}, &added_lamp);
    shade.add_component(runtime::mesh_component{});
    runtime::node& gone = scene.create_node(core::string_id{"box"});
    runtime::node& doomed_bulb = scene.create_node(core::string_id{"bulb"}, &gone);
    doomed_bulb.add_component(runtime::mesh_component{});
    runtime::node& box = scene.create_node(core::string_id{"box"});
    box.add_component(runtime::mesh_component{});
    runtime::node& bulb = scene.create_node(core::string_id{"bulb"}, &box);
    bulb.add_component(runtime::mesh_component{});
    runtime::node& loose = scene.create_node(core::string_id{"loose"});
    runtime::node& loose_box = scene.create_node(core::string_id{"box"}, &loose);
    loose_box.add_component(runtime::mesh_component{});
    scene.root.remove(loose);
    scene.destroy_node(gone);
    const std::filesystem::path file = directory.path() / "level.scene.json";
    REQUIRE(runtime::save_scene(scene).write(file));

    auto baked = std::make_shared<runtime::lightmap_asset>();
    baked->path = "lightmaps/level_0.lightmap.ktx2";
    for (runtime::node* target : {&added_lamp, &shade, &box, &bulb})
    {
        target->get_component<runtime::mesh_component>()->set_lightmap(baked);
        target->get_component<runtime::mesh_component>()->set_lightmap_scale_offset(
            core::math::vec4{0.5f, 0.5f, 0.0f, 0.0f});
    }
    std::string error;
    const std::vector<const runtime::node*> touched{&added_lamp, &shade, &box, &bulb};
    REQUIRE(runtime::write_baked_lightmaps(scene, file, error, true, touched));
    REQUIRE(runtime::write_baked_lightmaps(scene, file, error, false, touched));
    const nlohmann::json written = read_json(file);
    for (const char* name : {"lamp", "shade", "box", "bulb"})
    {
        CAPTURE(name);
        CHECK(mesh_fields(written, name)["lightmap"] == "lightmaps/level_0.lightmap.ktx2");
    }

    // A node the save leaves out fails the check before anything is written,
    // though a node it keeps has the same path of names.
    for (const runtime::node* left_out : {&doomed_bulb, &dropped_shade, &loose_box})
    {
        const std::string name{left_out->name().view()};
        CAPTURE(name);
        const std::vector<const runtime::node*> with_left_out{&box, left_out};
        CHECK_FALSE(runtime::write_baked_lightmaps(scene, file, error, true, with_left_out));
        CHECK(error.find("'" + name + "'") != std::string::npos);
    }
    CHECK(read_json(file) == written);

    // So does a mesh entry in the file whose fields are not an object.
    nlohmann::json broken = written;
    for (nlohmann::json& entry : broken["nodes"])
    {
        if (entry.value("name", std::string{}) == "box")
        {
            entry["components"][0]["fields"] = 1;
        }
    }
    const std::string broken_text = broken.dump();
    REQUIRE(core::os::write_file(file, broken_text.data(), broken_text.size()));
    CHECK_FALSE(runtime::write_baked_lightmaps(scene, file, error, true, touched));
    CHECK(error.find("box") != std::string::npos);
}

TEST_CASE("lighting bake: an irradiance volume's baked field goes into the scene file with the meshes")
{
    tests::temporary_directory directory;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::scene scene;
    runtime::node& probes = scene.create_node(core::string_id{"probes"});
    probes.add_component(runtime::irradiance_volume_component{});
    runtime::node& old_probes = scene.create_node(core::string_id{"old_probes"});
    old_probes.add_component(runtime::irradiance_volume_component{});
    auto earlier = std::make_shared<runtime::irradiance_volume_asset>();
    earlier->path = "lightmaps/level_volume_3.irradiance.ktx2";
    old_probes.get_component<runtime::irradiance_volume_component>()->set_baked(earlier);
    const std::filesystem::path file = directory.path() / "level.scene.json";
    REQUIRE(runtime::save_scene(scene).write(file));

    auto baked = std::make_shared<runtime::irradiance_volume_asset>();
    baked->path = "lightmaps/level_volume_0.irradiance.ktx2";
    probes.get_component<runtime::irradiance_volume_component>()->set_baked(baked);
    old_probes.get_component<runtime::irradiance_volume_component>()->set_baked(nullptr);
    std::string error;
    const std::vector<const runtime::node*> touched{&probes, &old_probes};
    REQUIRE(runtime::write_baked_lightmaps(scene, file, error, true, touched));
    REQUIRE(runtime::write_baked_lightmaps(scene, file, error, false, touched));
    const nlohmann::json written = read_json(file);
    const auto volume_fields = [&](const std::string& name) -> nlohmann::json
    {
        for (const nlohmann::json& entry : written["nodes"])
        {
            if (entry.value("name", std::string{}) == name)
            {
                for (const nlohmann::json& component : entry["components"])
                {
                    if (component["type"] == "irradiance_volume")
                    {
                        return component["fields"];
                    }
                }
            }
        }
        return nullptr;
    };
    CHECK(volume_fields("probes")["baked"] == "lightmaps/level_volume_0.irradiance.ktx2");
    CHECK(volume_fields("old_probes")["baked"] == "");
    CHECK(volume_fields("probes").contains("spacing"));
}

TEST_CASE("lighting bake: a mesh's model is found by its canonical key, under a relative content root too")
{
    tests::temporary_directory directory;
    directory.write_file("Models/Crate.gltf", "{}");
    // The relative root is the directory's name, from its parent as the
    // current directory, so it is relative whatever drive each lies on.
    const std::filesystem::path previous = std::filesystem::current_path();
    struct restore_directory
    {
        std::filesystem::path path;
        ~restore_directory()
        {
            std::error_code ignored;
            std::filesystem::current_path(path, ignored);
        }
    } restore{previous};
    for (const bool relative : {false, true})
    {
        std::filesystem::path root = directory.path();
        if (relative)
        {
            std::filesystem::current_path(directory.path().parent_path());
            root = directory.path().filename();
        }
        REQUIRE(core::default_vfs().mount_count() == 0);
        core::default_vfs().mount_directory(root);
        assets::asset_database database{root};
        database.scan();
        const runtime::model_index models{database};
        const std::string key =
            "gltf:" + core::default_vfs().canonical_key(core::os::utf8_path(std::string{"Models/Crate.gltf"})) +
            "#mesh0/prim0";
        const assets::asset_record* record = models.find(key);
        const std::string wrong =
            "gltf:" + core::os::path_to_utf8(directory.path() / "Models/Other.gltf") + "#mesh0/prim0";
        const assets::asset_record* none = models.find(wrong);
        const assets::asset_record* not_a_model = models.find("box:1,1,1");
        core::default_vfs().unmount_all();
        REQUIRE(record != nullptr);
        CHECK(record->path == "Models/Crate.gltf");
        CHECK(none == nullptr);
        CHECK(not_a_model == nullptr);
    }
}

namespace
{
    std::vector<std::byte> bytes_of(std::string_view text)
    {
        std::vector<std::byte> bytes(text.size());
        std::memcpy(bytes.data(), text.data(), text.size());
        return bytes;
    }

    std::string text_of(const std::filesystem::path& file)
    {
        std::string text;
        REQUIRE(core::os::read_text_file(file, text));
        return text;
    }
} // namespace

TEST_CASE("lighting bake: staged files replace their targets, and a failure leaves every target as it was")
{
    tests::temporary_directory directory;
    const std::filesystem::path a = directory.write_file("a.page", "old a");
    const std::filesystem::path b = directory.write_file("b.page", "old b");
    const std::filesystem::path c = directory.path() / "c.page";
    const std::vector<std::filesystem::path> targets{a, b, c};
    const std::vector<std::vector<std::byte>> contents{bytes_of("new a"), bytes_of("new b"), bytes_of("new c")};
    std::string error;

    SUBCASE("a swap puts every new file in place, and a commit drops what it kept")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        CHECK(text_of(a) == "new a");
        CHECK(text_of(c) == "new c");
        CHECK(staged.created() == std::vector<std::filesystem::path>{c});
        staged.commit();
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.old"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.new"));
    }
    SUBCASE("a write that fails touches no target")
    {
        // A directory where the second new file goes.
        std::filesystem::create_directories(directory.path() / "b.page.new" / "inside");
        runtime::staged_files staged;
        CHECK_FALSE(staged.stage(targets, contents, error));
        CHECK_FALSE(error.empty());
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.new"));
    }
    SUBCASE("a move that fails puts back the targets before it and leaves those after it alone")
    {
        // A full directory where the second target would be kept aside.
        std::filesystem::create_directories(directory.path() / "b.page.old" / "inside");
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        CHECK_FALSE(staged.swap(error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.old"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.new"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "b.page.new"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "c.page.new"));
    }
    SUBCASE("a swap put back after it succeeded restores the old files and removes the new names")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        CHECK(staged.put_back(error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
    }
    SUBCASE("staged files dropped before their commit put back what they did")
    {
        {
            runtime::staged_files staged;
            REQUIRE(staged.stage(targets, contents, error));
            REQUIRE(staged.swap(error));
        }
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "a.page.old"));
    }
    SUBCASE("a second swap changes nothing, so the old files can still be put back")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        REQUIRE(staged.swap(error));
        CHECK(text_of(a) == "new a");
        CHECK(text_of(directory.path() / "a.page.old") == "old a");
        CHECK(staged.put_back(error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
    }
    SUBCASE("a second stage puts back what the first did")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        const std::vector<std::filesystem::path> first{a};
        const std::vector<std::vector<std::byte>> again{bytes_of("newer a")};
        REQUIRE(staged.stage(first, again, error));
        CHECK(text_of(a) == "old a");
        CHECK(text_of(b) == "old b");
        CHECK_FALSE(std::filesystem::exists(c));
        REQUIRE(staged.swap(error));
        staged.commit();
        CHECK(text_of(a) == "newer a");
        CHECK(text_of(b) == "old b");
    }
    SUBCASE("a target that cannot be put back names the file that holds its earlier contents")
    {
        runtime::staged_files staged;
        REQUIRE(staged.stage(targets, contents, error));
        REQUIRE(staged.swap(error));
        // A full directory takes the first target's name.
        std::filesystem::remove(a);
        std::filesystem::create_directories(a / "inside");
        CHECK_FALSE(staged.put_back(error));
        CHECK(error.find(core::os::path_to_utf8(directory.path() / "a.page.old")) != std::string::npos);
        CHECK(error.find("b.page") == std::string::npos);
        CHECK(text_of(directory.path() / "a.page.old") == "old a");
        CHECK(text_of(b) == "old b");
    }
}

TEST_CASE("lighting bake: a job does not start without what a bake needs, and says why as bake_lighting does")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::scene scene;
    scene.create_node(core::string_id{"crate"}).add_component(runtime::mesh_component{});
    const runtime::lighting_bake_options options;
    std::string job_error;
    CHECK(runtime::lighting_bake_job::start(scene, options, job_error) == nullptr);
    std::string bake_error;
    CHECK_FALSE(runtime::bake_lighting(scene, options, bake_error).has_value());
    CHECK_FALSE(job_error.empty());
    CHECK(job_error == bake_error);
}

namespace
{
    // A scene of two irradiance volumes in a content root of its own, on a
    // null device that runs compute: a bake traces their probes through
    // nothing, every result zero, which is enough to run a job's steps.
    struct volume_bake
    {
        volume_bake()
        {
            device.set_runs_compute(true);
            database.scan();
            services.gpu = &device;
            services.asset_database = &database;
            scene.set_services(&services);
            for (const char* name : {"hall", "porch"})
            {
                runtime::node& owner = scene.create_node(core::string_id{name});
                runtime::irradiance_volume_component volume;
                volume.set_size(core::math::vec3{2.0f, 2.0f, 2.0f});
                volume.set_spacing(1.0f);
                owner.add_component(std::move(volume));
            }
            options.name = "volumes";
            options.sky = core::math::vec3{0.0f, 0.0f, 0.0f};
            options.trace.samples = 16;
            options.trace.samples_per_pass = 8;
        }

        // The baked files the bakes wrote under the content root (not their metas, whose GUIDs are new each
        // time), by name.
        std::vector<std::string> written() const
        {
            std::vector<std::string> files;
            std::error_code ignored;
            for (const auto& entry : std::filesystem::directory_iterator{content.root() / "lightmaps", ignored})
            {
                if (entry.path().extension() == ".ktx2")
                {
                    files.push_back(entry.path().filename().string());
                }
            }
            std::sort(files.begin(), files.end());
            return files;
        }

        // The volumes holding a baked volume.
        std::size_t baked()
        {
            std::size_t count = 0;
            scene.each<runtime::irradiance_volume_component>(
                [&count](runtime::node&, const runtime::irradiance_volume_component& volume)
                {
                    if (volume.baked() != nullptr)
                    {
                        ++count;
                    }
                });
            return count;
        }

        rendering_engine::gpu::backend::null::null_device device;
        tests::mounted_content content;
        assets::asset_database database{content.root()};
        runtime::engine_services services;
        runtime::scene scene;
        runtime::lighting_bake_options options;
    };
} // namespace

TEST_CASE("lighting bake: a job stepped with no budget runs one dispatch a step and bakes what bake_lighting bakes")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::warn};
    std::vector<std::vector<std::byte>> whole;
    {
        volume_bake bake;
        std::string error;
        const std::optional<runtime::lighting_bake_result> result =
            runtime::bake_lighting(bake.scene, bake.options, error);
        REQUIRE_MESSAGE(result.has_value(), error);
        CHECK(result->volumes.size() == 2);
        CHECK(bake.device.pipeline_errors().empty());
        for (const std::string& file : bake.written())
        {
            whole.push_back(bytes_of(tests::read_file(bake.content.root() / "lightmaps" / file)));
        }
    }

    volume_bake bake;
    std::string error;
    const std::unique_ptr<runtime::lighting_bake_job> job =
        runtime::lighting_bake_job::start(bake.scene, bake.options, error);
    REQUIRE_MESSAGE(job != nullptr, error);
    CHECK(job->state() == runtime::lighting_bake_job::status::running);
    std::size_t steps = 0;
    float fraction = job->fraction();
    while (job->state() == runtime::lighting_bake_job::status::running)
    {
        const std::size_t submits = bake.device.submit_count();
        const runtime::lighting_bake_job::status state = job->step(std::chrono::steady_clock::duration::zero());
        ++steps;
        REQUIRE(steps < 10000);
        if (state == runtime::lighting_bake_job::status::running)
        {
            // Every step but the last moves the trace on by one dispatch.
            CHECK(bake.device.submit_count() == submits + 1);
            CHECK(job->fraction() >= fraction);
            fraction = job->fraction();
        }
    }
    REQUIRE_MESSAGE(job->state() == runtime::lighting_bake_job::status::finished, job->error());
    CHECK(steps == bake.device.submit_count() + 1);
    CHECK(job->fraction() == 1.0f);
    REQUIRE(job->result().has_value());
    CHECK(job->result()->volumes.size() == 2);
    CHECK(bake.baked() == 2);
    CHECK(bake.device.pipeline_errors().empty());

    const std::vector<std::string> files = bake.written();
    REQUIRE(files.size() == whole.size());
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        CHECK(bytes_of(tests::read_file(bake.content.root() / "lightmaps" / files[i])) == whole[i]);
    }
}

TEST_CASE("lighting bake: a cancelled job writes nothing, assigns nothing and lets go of its GPU resources at once")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::warn};
    volume_bake bake;
    const std::size_t textures = bake.device.texture_count();
    const std::size_t pipelines = bake.device.pipeline_count();
    std::string error;
    const std::unique_ptr<runtime::lighting_bake_job> job =
        runtime::lighting_bake_job::start(bake.scene, bake.options, error);
    REQUIRE_MESSAGE(job != nullptr, error);
    REQUIRE(job->step(std::chrono::steady_clock::duration::zero()) == runtime::lighting_bake_job::status::running);
    CHECK(job->fraction() > 0.0f);
    CHECK(bake.device.texture_count() > textures);
    CHECK(bake.device.pipeline_count() > pipelines);

    job->cancel();
    CHECK(job->state() == runtime::lighting_bake_job::status::failed);
    CHECK(job->error() == "the bake was stopped");
    CHECK(bake.device.texture_count() == textures);
    CHECK(bake.device.pipeline_count() == pipelines);
    // Stepping a cancelled job does nothing.
    const std::size_t submits = bake.device.submit_count();
    CHECK(job->step(std::chrono::hours{1}) == runtime::lighting_bake_job::status::failed);
    CHECK(bake.device.submit_count() == submits);
    CHECK_FALSE(job->result().has_value());
    CHECK(bake.written().empty());
    CHECK(bake.baked() == 0);
}

TEST_CASE("lighting bake: a node destroyed between a job's steps fails it, with nothing written or assigned")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    volume_bake bake;
    std::string error;
    const std::unique_ptr<runtime::lighting_bake_job> job =
        runtime::lighting_bake_job::start(bake.scene, bake.options, error);
    REQUIRE_MESSAGE(job != nullptr, error);
    REQUIRE(job->step(std::chrono::steady_clock::duration::zero()) == runtime::lighting_bake_job::status::running);
    runtime::node* porch = bake.scene.find(core::string_id{"porch"});
    REQUIRE(porch != nullptr);
    bake.scene.destroy_node(*porch);
    bake.scene.apply_deferred();
    REQUIRE(bake.scene.find(core::string_id{"porch"}) == nullptr);

    std::size_t steps = 0;
    while (job->step(std::chrono::hours{1}) == runtime::lighting_bake_job::status::running)
    {
        REQUIRE(++steps < 10000);
    }
    CHECK(job->state() == runtime::lighting_bake_job::status::failed);
    CHECK(job->error().find("destroyed") != std::string::npos);
    CHECK_FALSE(job->result().has_value());
    CHECK(bake.written().empty());
    CHECK(bake.baked() == 0);
}
