// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

// The asynchronous loads run against scene managers handed services of the
// test's own: an I/O thread, a job pool and an asset database over a content
// root of a temporary directory, mounted in the process VFS.
namespace
{
    // A level of three nodes, one under another; the third's name is the path of an asset the database lists, so
    // the level names that file, which the load reads before it instantiates the level.
    constexpr const char* k_forest = R"({"format": "alphaengine.scene", "version": 3, "nodes": [
        {"id": 1, "name": "ground", "parent": null, "active": true},
        {"id": 2, "name": "tree", "parent": 1, "active": true},
        {"id": 3, "name": "textures/bark.png", "parent": null, "active": true}]})";

    struct loading_fixture
    {
        loading_fixture()
        {
            REQUIRE(core::default_vfs().mount_count() == 0);
            content.write_file("levels/forest.scene.json", k_forest);
            content.write_file("levels/broken.scene.json", "{ not a scene");
            content.write_file("textures/bark.png", "png bytes");
            core::default_vfs().mount_directory(content.path());
            {
                const tests::scoped_log_level quiet{core::logging::verbosity::error};
                database.scan();
            }
            services.io = &io;
            services.jobs = &jobs;
            services.asset_database = &database;
            scenes.init();
        }

        ~loading_fixture()
        {
            scenes.quit();
            core::default_vfs().unmount_all();
        }

        loading_fixture(const loading_fixture&) = delete;
        loading_fixture& operator=(const loading_fixture&) = delete;

        // Moves the loads along until @p load ends (a bounded wait on the I/O thread and the job pool).
        void finish(const runtime::scene_load& load)
        {
            for (int attempt = 0; attempt < 5000 && !load.done(); ++attempt)
            {
                // Without an I/O thread the reads are served here, as the engine does between two frames.
                io.serve_pending();
                scenes.pump_loads();
                if (!load.done())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{1});
                }
            }
            REQUIRE(load.done());
        }

        tests::temporary_directory content;
        assets::asset_database database{content.path(), true};
        core::async_io io{core::default_vfs()};
        core::job_pool jobs;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };

    // The names of @p node's subtree, depth-first, each with its depth.
    void names_of(const runtime::node& node, int depth, std::vector<std::string>& out)
    {
        for (const runtime::node* child : node.children())
        {
            out.push_back(std::to_string(depth) + ":" + std::string{child->name().view()});
            names_of(*child, depth + 1, out);
        }
    }

    std::vector<std::string> names_of(const runtime::scene& scene)
    {
        std::vector<std::string> names;
        names_of(scene.root, 0, names);
        return names;
    }
} // namespace

TEST_CASE("scene loading: an asynchronous load instantiates the same nodes as load_scene and reports its progress")
{
    loading_fixture fixture;
    std::vector<std::string> expected;
    {
        rendering_engine::render_world world;
        runtime::scene_manager at_once{world};
        at_once.init();
        const runtime::scene* loaded = runtime::load_scene(at_once, "levels/forest.scene.json");
        REQUIRE(loaded != nullptr);
        expected = names_of(*loaded);
        at_once.quit();
    }
    REQUIRE(expected.size() == 3);

    const runtime::scene_load load = fixture.scenes.load_async("levels/forest.scene.json");
    REQUIRE(load.valid());
    CHECK_FALSE(load.done());
    CHECK(load.scene_name() == core::string_id{"forest"});
    CHECK(load.files_total() == 1);
    CHECK(load.progress() == doctest::Approx(0.0f));
    CHECK(fixture.scenes.loads_pending() == 1);
    CHECK(fixture.scenes.find(core::string_id{"forest"}) == nullptr);

    fixture.finish(load);
    CHECK_FALSE(load.failed());
    CHECK(load.error().empty());
    // The level and the texture it names.
    CHECK(load.files_total() == 2);
    CHECK(load.files_read() == 2);
    CHECK(load.progress() == doctest::Approx(1.0f));
    CHECK(fixture.scenes.loads_pending() == 0);
    runtime::scene* scene = fixture.scenes.find(core::string_id{"forest"});
    REQUIRE(scene != nullptr);
    CHECK(&fixture.scenes.active_scene() == scene);
    CHECK(scene->source_path() == std::filesystem::path{"levels/forest.scene.json"});
    CHECK(names_of(*scene) == expected);
}

TEST_CASE("scene loading: an asynchronous load by GUID, additive, keeps the scenes loaded")
{
    loading_fixture fixture;
    const runtime::scene_load first = fixture.scenes.load_async("levels/forest.scene.json");
    fixture.finish(first);
    REQUIRE_FALSE(first.failed());
    runtime::scene& level = fixture.scenes.load(core::string_id{"other"}, runtime::load_mode::additive);

    const std::optional<core::guid> id = fixture.database.guid_of("levels/forest.scene.json");
    REQUIRE(id.has_value());
    const runtime::scene_load again = fixture.scenes.load_async(id->to_string(), runtime::load_mode::additive);
    CHECK(again.path() == std::filesystem::path{"levels/forest.scene.json"});
    fixture.finish(again);
    CHECK_FALSE(again.failed());
    CHECK(fixture.scenes.find(core::string_id{"other"}) == &level);
    CHECK(fixture.scenes.find(core::string_id{"forest"}) != nullptr);
}

TEST_CASE("scene loading: a file that cannot be read or parsed fails the load, naming it, and leaves the scenes")
{
    loading_fixture fixture;
    runtime::scene& kept = fixture.scenes.load(core::string_id{"kept"});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};

    const runtime::scene_load missing = fixture.scenes.load_async("levels/missing.scene.json");
    fixture.finish(missing);
    CHECK(missing.failed());
    CHECK(missing.error().find("levels/missing.scene.json") != std::string::npos);

    const runtime::scene_load broken = fixture.scenes.load_async("levels/broken.scene.json");
    fixture.finish(broken);
    CHECK(broken.failed());
    CHECK(broken.error().find("levels/broken.scene.json") != std::string::npos);

    // A file the level names that is gone by the time the load reads it.
    std::filesystem::remove(fixture.content.path() / "textures/bark.png");
    const runtime::scene_load gone = fixture.scenes.load_async("levels/forest.scene.json");
    fixture.finish(gone);
    CHECK(gone.failed());
    CHECK(gone.error().find("textures/bark.png") != std::string::npos);
    CHECK(fixture.scenes.find(core::string_id{"forest"}) == nullptr);

    const runtime::scene_load unknown = fixture.scenes.load_async("0123456789abcdef0123456789abcdef");
    CHECK(unknown.failed());
    CHECK(unknown.error().find("0123456789abcdef0123456789abcdef") != std::string::npos);

    CHECK(&fixture.scenes.active_scene() == &kept);
    CHECK(fixture.scenes.loads_pending() == 0);
}

TEST_CASE("scene loading: without an I/O thread or a job pool a load reads and parses at the next pump")
{
    loading_fixture fixture;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    const runtime::scene_load load = scenes.load_async("levels/forest.scene.json");
    CHECK_FALSE(load.done());
    scenes.pump_loads();
    CHECK(load.done());
    CHECK_FALSE(load.failed());
    // No asset database to name the files the level references: the level alone.
    CHECK(load.files_total() == 1);
    CHECK(scenes.find(core::string_id{"forest"}) != nullptr);
    scenes.quit();
}
