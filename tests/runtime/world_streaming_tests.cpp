// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <assets/foliage.hpp>
#include <assets/terrain.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/world_streaming.hpp>
#include <tests/support/test_support.hpp>

#if ALPHA_WITH_PHYSICS
#include <runtime/physics/physics_world.hpp>
#endif

#if ALPHA_WITH_SCRIPTING
#include <runtime/components/behavior_component.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#endif

// The streamer runs against an engine constructed without being initialised
// (no window, GPU or audio device), with its scenes, its I/O thread and its
// job pool up, over a world of four cells in a row along x, each a box 10
// metres wide whose scene file holds one node named after it.

namespace
{
    using runtime::cell_state;

    std::string cell_scene(int index)
    {
        return R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1, "name": "cell_)" +
               std::to_string(index) + R"(", "parent": null, "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})";
    }

    constexpr const char* k_level = R"({"format": "alphaengine.scene", "version": 3, "nodes": [
        {"id": 1, "name": "sky", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})";

    // The row's layout, cell i's scene named by @p scene_of(i).
    assets::world_layout row_layout(const std::function<std::string(int)>& scene_of)
    {
        assets::world_layout layout;
        layout.cell_size = 10.0f;
        layout.streaming.unload_margin = 8.0f;
        layout.streaming.max_loaded_cells = 8;
        layout.streaming.budget_ms = 100.0f;
        for (int index = 0; index < 4; ++index)
        {
            const float x = 10.0f * static_cast<float>(index);
            layout.cells.push_back({.name = "c" + std::to_string(index),
                                    .scene = scene_of(index),
                                    .min = core::math::vec3{x, 0.0f, 0.0f},
                                    .max = core::math::vec3{x + 10.0f, 10.0f, 10.0f}});
        }
        return layout;
    }

    std::string cell_path(int index)
    {
        return "world/cell_" + std::to_string(index) + ".scene.json";
    }

    // Writes the row's cell scenes, its persistent level and its world file under @p directory.
    void write_row(const tests::temporary_directory& directory)
    {
        for (int index = 0; index < 4; ++index)
        {
            directory.write_file(cell_path(index), cell_scene(index));
        }
        directory.write_file("world/level.scene.json", k_level);
        assets::world_layout layout = row_layout(cell_path);
        layout.persistent_level = "world/level.scene.json";
        directory.write_file("world/row.world.json", assets::to_json(layout));
    }

    struct streaming_fixture
    {
        streaming_fixture()
        {
            REQUIRE(core::default_vfs().mount_count() == 0);
#if ALPHA_WITH_SCRIPTING
            engine.scripts->init(engine.services());
#endif
            engine.scenes->init();
            runtime::node& node = engine.scenes->persistent_scene().create_node(core::string_id{"player"});
            node.add_component<runtime::streaming_source_component>(
                runtime::streaming_source_component{.radius = 1.0f});
            source = node.handle();
            move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
        }

        ~streaming_fixture()
        {
            engine.world->unload_world();
            engine.world->update();
            engine.scenes->quit();
#if ALPHA_WITH_SCRIPTING
            engine.scripts->quit();
#endif
            core::default_vfs().unmount_all();
        }

        streaming_fixture(const streaming_fixture&) = delete;
        streaming_fixture& operator=(const streaming_fixture&) = delete;

        runtime::world_streamer& world()
        {
            return *engine.world;
        }

        void move_to(const core::math::vec3& position, std::optional<float> radius = std::nullopt)
        {
            runtime::node* node = source.get();
            REQUIRE(node != nullptr);
            node->transform.set_position(position);
            if (radius)
            {
                node->get_component<runtime::streaming_source_component>()->radius = *radius;
            }
            engine.scenes->propagate_transforms();
        }

        // One frame of the scenes' update and streaming, as the scheduler runs them, after the reads a build without
        // an I/O thread serves between two frames.
        void frame()
        {
            engine.io->serve_pending();
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.world->update();
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
        }

        // Runs frames until nothing is on its way in (a bounded wait on the I/O thread and the job pool).
        void settle()
        {
            for (int attempt = 0; attempt < 2000; ++attempt)
            {
                frame();
                if (world().stats().pending == 0 && attempt > 0)
                {
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
            FAIL("the world did not settle");
        }

        cell_state state(std::size_t index)
        {
            REQUIRE(index < world().cells().size());
            return world().cells()[index].state;
        }

        bool scene_loaded(int index)
        {
            return engine.scenes->find(core::string_id{"world:c" + std::to_string(index)}) != nullptr;
        }

        runtime::engine engine{runtime::engine_settings{}};
        runtime::node_handle source;
    };
} // namespace

TEST_CASE("world streaming: the cells within a source's radius load as additive scenes, nearest first")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);

    REQUIRE(fixture.world().load_world("world/row.world.json"));
    CHECK(fixture.world().has_world());
    fixture.settle();

    REQUIRE(fixture.world().layout() != nullptr);
    CHECK(fixture.engine.scenes->find(core::string_id{"level"}) != nullptr);
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::unloaded);
    CHECK(fixture.scene_loaded(0));
    CHECK_FALSE(fixture.scene_loaded(1));
    runtime::scene* cell = fixture.engine.scenes->find(core::string_id{"world:c0"});
    REQUIRE(cell != nullptr);
    CHECK(cell->source_path() == std::filesystem::path{cell_path(0)});

    // A wider radius reaches the next cell: 5 m to its box, 1 m inside the 6 m radius.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 6.0f);
    fixture.settle();
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.world().cells()[1].gap == doctest::Approx(-1.0f));
    CHECK(fixture.state(2) == cell_state::unloaded);
    CHECK(fixture.world().stats().loaded == 2);
    CHECK(fixture.world().stats().cells_loaded == 2);
    CHECK(fixture.world().stats().last_ms >= 0.0);
}

TEST_CASE("world streaming: a loaded cell stays until every source is past its radius and the unload margin")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(row_layout(cell_path));
    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f}, 1.0f);
    fixture.settle();
    CHECK(fixture.state(1) == cell_state::activated);

    // Into cell 2: cell 1's box is 5 m away, 4 m past the radius, within the 8 m margin, so it stays.
    fixture.move_to(core::math::vec3{25.0f, 5.0f, 5.0f});
    fixture.settle();
    CHECK(fixture.state(2) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.world().cells()[1].gap == doctest::Approx(4.0f));

    // Into cell 3: cell 1 is 15 m away, past the margin, and unloads; cell 2 is within it.
    fixture.move_to(core::math::vec3{35.0f, 5.0f, 5.0f});
    fixture.settle();
    CHECK(fixture.state(1) == cell_state::unloaded);
    CHECK_FALSE(fixture.scene_loaded(1));
    CHECK(fixture.state(2) == cell_state::activated);
    CHECK(fixture.state(3) == cell_state::activated);
    CHECK(fixture.world().stats().cells_unloaded == 1);
    CHECK(fixture.world().stats().peak_loaded == 2);
}

TEST_CASE("world streaming: no more cells than the world's limit are loaded or loading, the nearest first")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.streaming.max_loaded_cells = 2;
    fixture.world().load_world(std::move(layout));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 100.0f);
    for (int frame = 0; frame < 50; ++frame)
    {
        fixture.frame();
        CHECK(fixture.world().stats().loaded + fixture.world().stats().pending <= 2);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.state(2) == cell_state::unloaded);
    CHECK(fixture.state(3) == cell_state::unloaded);
}

TEST_CASE("world streaming: with no budget left, an update instantiates one cell and leaves the rest ready")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.streaming.budget_ms = 0.0f;
    fixture.world().load_world(std::move(layout));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 100.0f);

    // The first update starts the reads, and the next hands what they read to the job pool. Wait for every parse, so
    // that the cells are ready at once, then count what each update instantiates.
    fixture.frame();
    fixture.engine.io->wait_idle();
    fixture.frame();
    fixture.engine.jobs->wait_idle();
    std::uint64_t before = fixture.world().stats().cells_loaded;
    bool saw_ready_left = false;
    for (int attempt = 0; attempt < 2000 && fixture.world().stats().loaded < 4; ++attempt)
    {
        fixture.frame();
        const std::uint64_t after = fixture.world().stats().cells_loaded;
        CHECK(after - before <= 1);
        before = after;
        for (const runtime::cell_status& status : fixture.world().cells())
        {
            saw_ready_left = saw_ready_left || status.state == cell_state::ready;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK(fixture.world().stats().loaded == 4);
    CHECK(saw_ready_left);
}

TEST_CASE("world streaming: a cell whose scene cannot be read fails, logged, and the rest stream")
{
    tests::temporary_directory directory;
    write_row(directory);
    std::filesystem::remove(directory.path() / cell_path(1));
    directory.write_file(cell_path(2), "{ not a scene");
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(row_layout(cell_path));
    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f}, 20.0f);
    {
        tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        fixture.settle();
    }
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::failed);
    CHECK(fixture.state(2) == cell_state::failed);
    CHECK(fixture.state(3) == cell_state::activated);
    CHECK(runtime::to_string(cell_state::failed) == "failed");
}

TEST_CASE("world streaming: unloading the world unloads its cells and its persistent level")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 6.0f);
    fixture.settle();
    REQUIRE(fixture.scene_loaded(0));
    REQUIRE(fixture.scene_loaded(1));

    fixture.world().unload_world();
    CHECK_FALSE(fixture.world().has_world());
    fixture.frame();
    CHECK(fixture.world().layout() == nullptr);
    CHECK(fixture.world().cells().empty());
    CHECK_FALSE(fixture.scene_loaded(0));
    CHECK_FALSE(fixture.scene_loaded(1));
    CHECK(fixture.engine.scenes->find(core::string_id{"level"}) == nullptr);
}

TEST_CASE("world streaming: a world packed into an archive streams as it does from loose files")
{
    tests::temporary_directory content;
    write_row(content);
    tests::temporary_directory output;
    const std::filesystem::path archive = output.path() / "content.apak";
    std::string error;
    REQUIRE_MESSAGE(core::write_archive_from_directory(content.path(), archive, error), error);
    std::filesystem::remove_all(content.path() / "world");

    streaming_fixture fixture;
    core::default_vfs().mount(std::make_unique<core::archive_mount>(archive));
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f}, 6.0f);
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.state(2) == cell_state::activated);
    CHECK(fixture.state(3) == cell_state::unloaded);
    CHECK(fixture.engine.scenes->find(core::string_id{"level"}) != nullptr);
}

TEST_CASE("world streaming: a cell names its scene by the GUID the asset database gives it")
{
    tests::temporary_directory directory;
    write_row(directory);
    assets::asset_database database{directory.path()};
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    database.scan();
    const std::optional<core::guid> id = database.guid_of(cell_path(0));
    REQUIRE(id.has_value());

    fixture.world().set_asset_database(&database);
    fixture.world().load_world(
        row_layout([&id](int index) { return index == 0 ? id->to_string() : cell_path(index); }));
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);

    // Without the database the GUID names nothing: the cell fails, logged.
    fixture.world().set_asset_database(nullptr);
    fixture.world().load_world(
        row_layout([&id](int index) { return index == 0 ? id->to_string() : cell_path(index); }));
    {
        tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        fixture.settle();
    }
    CHECK(fixture.state(0) == cell_state::failed);
    CHECK_FALSE(fixture.scene_loaded(0));
}

TEST_CASE("world streaming: at the cell limit a cell within the radius takes the place of one kept by the margin")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.streaming.max_loaded_cells = 2;
    layout.streaming.unload_margin = 30.0f;
    fixture.world().load_world(std::move(layout));
    fixture.frame();

    // Walking along the row with a 1 m radius, every cell behind stays within the 30 m margin, so only eviction
    // makes room for the cell entered.
    for (int index = 0; index < 4; ++index)
    {
        CAPTURE(index);
        fixture.move_to(core::math::vec3{10.0f * static_cast<float>(index) + 5.0f, 5.0f, 5.0f}, 1.0f);
        for (int frame = 0; frame < 2000 && fixture.state(static_cast<std::size_t>(index)) != cell_state::activated;
             ++frame)
        {
            fixture.frame();
            CHECK(fixture.world().stats().loaded + fixture.world().stats().pending <= 2);
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        CHECK(fixture.state(static_cast<std::size_t>(index)) == cell_state::activated);
    }
    // The cell kept is the one next to the source, not the one farthest behind it.
    CHECK(fixture.state(2) == cell_state::activated);
    CHECK(fixture.state(0) == cell_state::unloaded);
    CHECK(fixture.state(1) == cell_state::unloaded);
}

TEST_CASE("world streaming: with no budget left, an update unloads one cell and the rest wait their turn")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.streaming.budget_ms = 0.0f;
    fixture.world().load_world(std::move(layout));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 100.0f);
    fixture.settle();
    for (int frame = 0; frame < 10; ++frame)
    {
        fixture.frame();
    }
    REQUIRE(fixture.world().stats().loaded == 4);

    // A teleport far from every cell: one unload an update, the farthest first.
    fixture.move_to(core::math::vec3{1000.0f, 5.0f, 5.0f}, 1.0f);
    fixture.frame();
    CHECK(fixture.world().stats().cells_unloaded == 1);
    CHECK(fixture.state(0) == cell_state::unloaded);
    CHECK(fixture.world().stats().loaded == 3);
    fixture.frame();
    CHECK(fixture.world().stats().cells_unloaded == 2);
    fixture.frame();
    fixture.frame();
    CHECK(fixture.world().stats().loaded == 0);
    CHECK(fixture.world().stats().cells_unloaded == 4);
}

TEST_CASE("world streaming: a cell whose scene was unloaded elsewhere streams in again")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    fixture.settle();
    REQUIRE(fixture.scene_loaded(0));

    CHECK(fixture.engine.scenes->unload(core::string_id{"world:c0"}));
    fixture.engine.scenes->apply_deferred();
    REQUIRE_FALSE(fixture.scene_loaded(0));
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.scene_loaded(0));
    CHECK(fixture.world().stats().cells_loaded == 2);
    CHECK(fixture.world().stats().cells_unloaded == 1);
}

TEST_CASE("world streaming: a single-mode load that takes the persistent level ends the world")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    fixture.settle();
    REQUIRE(fixture.scene_loaded(0));

    fixture.engine.scenes->load(core::string_id{"menu"}, runtime::load_mode::single);
    fixture.engine.scenes->apply_deferred();
    fixture.frame();
    CHECK_FALSE(fixture.world().has_world());
    CHECK(fixture.world().layout() == nullptr);
    CHECK(fixture.world().cells().empty());
    CHECK(fixture.engine.scenes->find(core::string_id{"menu"}) != nullptr);
}

TEST_CASE("world streaming: while no streaming source exists the cells stay as they are")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(row_layout(cell_path));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 6.0f);
    fixture.settle();
    REQUIRE(fixture.world().stats().loaded == 2);

    runtime::node* player = fixture.source.get();
    REQUIRE(player != nullptr);
    fixture.engine.scenes->persistent_scene().destroy_node(*player);
    for (int frame = 0; frame < 5; ++frame)
    {
        fixture.frame();
    }
    CHECK(fixture.source.get() == nullptr);
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.world().stats().cells_unloaded == 0);
}

namespace
{
    std::string hlod_path(int index)
    {
        return "world/row.hlod/c" + std::to_string(index) + ".scene.json";
    }

    // The row as the cook gives it HLODs: each cell names a scene of one node, drawn within 12 m of a source.
    assets::world_layout cooked_row_layout(const tests::temporary_directory& directory)
    {
        assets::world_layout layout = row_layout(cell_path);
        layout.streaming.hlod_distance = 12.0f;
        for (int index = 0; index < 4; ++index)
        {
            directory.write_file(hlod_path(index),
                                 R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1, "name": "hlod",
                "parent": null, "active": true,
                "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})");
            layout.cells[static_cast<std::size_t>(index)].hlod = hlod_path(index);
        }
        return layout;
    }

    bool hlod_shown(streaming_fixture& fixture, int index)
    {
        return fixture.engine.scenes->find(core::string_id{"world:hlod:c" + std::to_string(index)}) != nullptr;
    }
} // namespace

TEST_CASE("world streaming: a cell's HLOD shows exactly while the cell is out of reach but within the HLOD distance")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(cooked_row_layout(directory));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);
    fixture.settle();
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 1); ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }

    // Cell 0 is loaded and draws itself; cell 1 is 5 m away, within 12 m; cells 2 and 3 are 15 and 25 m away.
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK_FALSE(hlod_shown(fixture, 0));
    CHECK(hlod_shown(fixture, 1));
    CHECK(fixture.world().cells()[1].hlod == cell_state::loaded);
    CHECK_FALSE(hlod_shown(fixture, 2));
    CHECK_FALSE(hlod_shown(fixture, 3));
    CHECK(fixture.world().stats().hlods == 1);

    // Into cell 1: its HLOD stays while the cell is on its way in and goes in the update the cell comes in.
    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f});
    for (int frame = 0; frame < 2000 && fixture.state(1) != cell_state::activated; ++frame)
    {
        fixture.frame();
        CHECK(hlod_shown(fixture, 1) == (fixture.state(1) != cell_state::activated));
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(fixture.state(1) == cell_state::activated);
    CHECK_FALSE(hlod_shown(fixture, 1));
    fixture.settle();
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 2); ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    // Cell 0 is kept by the margin and still draws itself; cell 2 is now 5 m away; cell 3 is 15 m away.
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK_FALSE(hlod_shown(fixture, 0));
    CHECK(hlod_shown(fixture, 2));
    CHECK_FALSE(hlod_shown(fixture, 3));

    // Far from every cell, past the HLOD distance and the margin: nothing is drawn.
    fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
    for (int frame = 0; frame < 20; ++frame)
    {
        fixture.frame();
    }
    CHECK(fixture.world().stats().hlods == 0);
    CHECK(fixture.world().stats().loaded == 0);
}

TEST_CASE("world streaming: an uncooked world, which names no HLOD, draws none")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.streaming.hlod_distance = 100.0f;
    fixture.world().load_world(std::move(layout));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);
    fixture.settle();
    for (int frame = 0; frame < 20; ++frame)
    {
        fixture.frame();
    }
    CHECK(fixture.world().stats().hlods == 0);
    for (int index = 0; index < 4; ++index)
    {
        CHECK_FALSE(hlod_shown(fixture, index));
        CHECK(fixture.world().cells()[static_cast<std::size_t>(index)].hlod == cell_state::unloaded);
    }
}

TEST_CASE("world streaming: no more HLODs than the world's limit draw, the nearest first, margin-kept ones evicted")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = cooked_row_layout(directory);
    layout.streaming.hlod_distance = 22.0f;
    layout.streaming.unload_margin = 30.0f;
    layout.streaming.max_loaded_hlods = 1;
    fixture.world().load_world(std::move(layout));

    // 20 m off the row, out of every cell's reach: over cell 1, cells 0, 1 and 2 are within 22 m (20, 20.6 and
    // 20.6 m), and only the nearest, cell 1's, draws.
    fixture.move_to(core::math::vec3{15.0f, 30.0f, 5.0f}, 1.0f);
    fixture.frame();
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 1); ++frame)
    {
        fixture.frame();
        CHECK(fixture.world().stats().hlods <= 1);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK(hlod_shown(fixture, 1));
    CHECK_FALSE(hlod_shown(fixture, 0));
    CHECK_FALSE(hlod_shown(fixture, 2));
    CHECK(fixture.world().stats().loaded == 0);

    // Over cell 3: cell 1 is 25 m away, past the distance but kept by the 30 m margin; cell 3's HLOD, within the
    // distance, takes its place at the limit.
    fixture.move_to(core::math::vec3{35.0f, 30.0f, 5.0f});
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 3); ++frame)
    {
        fixture.frame();
        CHECK(fixture.world().stats().hlods <= 1);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK(hlod_shown(fixture, 3));
    CHECK_FALSE(hlod_shown(fixture, 1));
    CHECK(fixture.world().stats().peak_hlods == 1);
}

namespace
{
    // How far the source at @p x on the row's middle line is from cell @p index's box.
    float distance_to_cell(float x, int index)
    {
        const float low = 10.0f * static_cast<float>(index);
        return std::max({0.0f, low - x, x - (low + 10.0f)});
    }

    // Walks the source from x = 5 to x = 70 half a metre a frame and checks, every frame, that a cell drawn once,
    // by itself or by its HLOD, stays drawn while it is within the HLOD distance.
    void walk_out(streaming_fixture& fixture, float hlod_distance)
    {
        bool covered[4] = {false, false, false, false};
        for (int step = 0; step <= 130; ++step)
        {
            const float x = 5.0f + 0.5f * static_cast<float>(step);
            fixture.move_to(core::math::vec3{x, 5.0f, 5.0f});
            fixture.frame();
            for (int index = 0; index < 4; ++index)
            {
                const bool drawn = fixture.state(static_cast<std::size_t>(index)) == cell_state::activated ||
                                   hlod_shown(fixture, index);
                if (distance_to_cell(x, index) <= hlod_distance && covered[index])
                {
                    CAPTURE(x);
                    CAPTURE(index);
                    CHECK(drawn);
                }
                covered[index] = drawn;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
    }
} // namespace

TEST_CASE("world streaming: a cell left behind swaps to its HLOD in one update, leaving no hole")
{
    for (const bool at_limit : {false, true})
    {
        CAPTURE(at_limit);
        tests::temporary_directory directory;
        write_row(directory);
        streaming_fixture fixture;
        core::default_vfs().mount_directory(directory.path(), {}, false);
        assets::world_layout layout = cooked_row_layout(directory);
        layout.streaming.hlod_distance = 40.0f;
        if (at_limit)
        {
            // Every cell behind stays within the margin: only eviction at the limit of 2 unloads one.
            layout.streaming.max_loaded_cells = 2;
            layout.streaming.unload_margin = 30.0f;
        }
        fixture.world().load_world(std::move(layout));
        fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);
        fixture.frame();
        for (int frame = 0; frame < 2000 && fixture.world().stats().hlods < 3; ++frame)
        {
            fixture.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        REQUIRE(fixture.world().stats().hlods == 3);
        walk_out(fixture, 40.0f);
        CHECK(fixture.world().stats().cells_unloaded >= 2);
    }
}

TEST_CASE("world streaming: a save game never holds an HLOD")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    fixture.world().load_world(cooked_row_layout(directory));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);
    fixture.settle();
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 1); ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(hlod_shown(fixture, 1));

    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    fixture.engine.saves->quit();
    REQUIRE(save.has_value());
    // Neither as a level nor as a cell's state: an HLOD is only ever named by the world's layout.
    CHECK(save->levels().empty());
    REQUIRE(save->world().has_value());
    const nlohmann::json world = nlohmann::json::parse(*save->world());
    CHECK(world["cells"].empty());
    CHECK_FALSE(world.contains("hlods"));
}

namespace
{
    // The row with a crate a save marks in cell 0 and a persistent level whose sky a save marks.
    void write_saved_row(const tests::temporary_directory& directory)
    {
        write_row(directory);
        directory.write_file(cell_path(0), R"({"format": "alphaengine.scene", "version": 3, "nodes": [
            {"id": 1, "name": "cell_0", "parent": null, "active": true,
             "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}},
            {"id": 2, "name": "crate", "parent": null, "active": true,
             "transform": {"position": [5, 5, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
             "components": [{"type": "save", "fields": {}}]}]})");
        directory.write_file("world/level.scene.json", R"({"format": "alphaengine.scene", "version": 3, "nodes": [
            {"id": 1, "name": "sky", "parent": null, "active": true,
             "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
             "components": [{"type": "save", "fields": {}}]}]})");
    }

    runtime::scene* cell_scene_of(streaming_fixture& fixture, int index)
    {
        return fixture.engine.scenes->find(core::string_id{"world:c" + std::to_string(index)});
    }

    // Runs frames until cell @p index is in @p wanted, a bounded wait on the I/O thread and the job pool.
    void wait_for(streaming_fixture& fixture, int index, cell_state wanted)
    {
        fixture.frame();
        for (int frame = 0; frame < 2000 && fixture.state(static_cast<std::size_t>(index)) != wanted; ++frame)
        {
            fixture.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        REQUIRE(fixture.state(static_cast<std::size_t>(index)) == wanted);
    }
} // namespace

TEST_CASE("world streaming: a node destroyed in a cell stays destroyed after the cell unloads and loads again")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    runtime::node* crate = cell->find(core::string_id{"crate"});
    REQUIRE(crate != nullptr);
    cell->destroy_node(*crate);
    fixture.frame();

    fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::unloaded);
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"cell_0"}) != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) == nullptr);
}

TEST_CASE("world streaming: a save holds the world, which a restore streams again with its cells' and level's state")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);

    // The crate destroyed in cell 0, the persistent level's sky moved.
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    runtime::scene* level = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(level != nullptr);
    level->find(core::string_id{"sky"})->transform.set_position(core::math::vec3{0.0f, 0.0f, 42.0f});
    fixture.frame();

    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    // The world, not its level and cells, is what the save holds.
    CHECK(save->levels().empty());
    REQUIRE(save->world().has_value());
    CHECK(save->world()->find("world/row.world.json") != std::string::npos);

    // Gone, then restored: the same world streams the cells around the source, with their state.
    fixture.world().unload_world();
    fixture.frame();
    REQUIRE_FALSE(fixture.world().has_world());
    REQUIRE(fixture.engine.saves->restore(*save));
    CHECK(fixture.world().has_world());
    wait_for(fixture, 0, cell_state::activated);
    REQUIRE(fixture.world().layout() != nullptr);
    CHECK(fixture.world().layout()->cells.size() == 4);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) == nullptr);
    CHECK(cell->find(core::string_id{"cell_0"}) != nullptr);
    level = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(level != nullptr);
    CHECK(level->find(core::string_id{"sky"})->transform.get_position().z == doctest::Approx(42.0f));

    // Nothing of the world is loaded as a plain scene: every scene but the persistent one is the world's.
    for (std::size_t index = 0; index < fixture.engine.scenes->scene_count(); ++index)
    {
        runtime::scene& loaded = fixture.engine.scenes->scene_at(index);
        if (&loaded != &fixture.engine.scenes->persistent_scene())
        {
            CAPTURE(fixture.engine.scenes->name_of(loaded).c_str());
            CHECK(fixture.world().owns(loaded));
        }
    }
    CHECK(fixture.engine.scenes->find(core::string_id{"cell_0"}) == nullptr);
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: a world loaded from a layout in memory is saved whole and restored")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    fixture.world().load_world(row_layout(cell_path));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    fixture.frame();
    // Walked away: the cell's state is kept while it is unloaded, and saved from there.
    fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::unloaded);

    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    REQUIRE(save->world().has_value());
    CHECK(save->world()->find("\"layout\"") != std::string::npos);
    CHECK(save->world()->find("crate") != std::string::npos);

    fixture.world().unload_world();
    fixture.frame();
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
    REQUIRE(fixture.engine.saves->restore(*save));
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) == nullptr);
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: a restore while the world streams brings back the saved state in place of the live one")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* level = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(level != nullptr);
    fixture.engine.scenes->set_active_scene(*level);
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    CHECK(nlohmann::json::parse(*save->world())["active"] == true);

    // Played on after the save: the crate destroyed, the sky moved.
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    level->find(core::string_id{"sky"})->transform.set_position(core::math::vec3{0.0f, 0.0f, 42.0f});
    fixture.frame();

    REQUIRE(fixture.engine.saves->restore(*save));
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) != nullptr);
    level = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(level != nullptr);
    CHECK(level->find(core::string_id{"sky"})->transform.get_position().z == doctest::Approx(0.0f));
    CHECK(&fixture.engine.scenes->active_scene() == level);
    // One of each: the restore replaced the world rather than adding to it.
    std::size_t crates = 0;
    for (std::size_t index = 0; index < fixture.engine.scenes->scene_count(); ++index)
    {
        crates += fixture.engine.scenes->scene_at(index).find(core::string_id{"crate"}) != nullptr ? 1 : 0;
    }
    CHECK(crates == 1);
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: a node spawned in a cell comes back when the cell loads again")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    runtime::node& barrel = cell->create_node(core::string_id{"barrel"});
    barrel.add_component<runtime::save_component>(runtime::save_component{});
    barrel.transform.set_position(core::math::vec3{3.0f, 4.0f, 0.0f});
    cell->create_node(core::string_id{"lid"}, &barrel);
    fixture.frame();

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        CAPTURE(cycle);
        fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
        wait_for(fixture, 0, cell_state::unloaded);
        fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
        wait_for(fixture, 0, cell_state::activated);
        cell = cell_scene_of(fixture, 0);
        REQUIRE(cell != nullptr);
        runtime::node* again = cell->find(core::string_id{"barrel"});
        REQUIRE(again != nullptr);
        CHECK(again->transform.get_position().x == doctest::Approx(3.0f));
        CHECK(cell->find(core::string_id{"lid"}) != nullptr);
    }
}

TEST_CASE("world streaming: a save whose world file is gone fails and leaves the loaded scenes as they are")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());

    std::filesystem::remove(directory.path() / "world/row.world.json");
    std::string error;
    CHECK_FALSE(fixture.engine.saves->restore(*save, &error));
    CHECK(error.find("world") != std::string::npos);
    fixture.frame();
    CHECK(fixture.world().has_world());
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.engine.scenes->find(core::string_id{"level"}) != nullptr);
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: restoring a save taken with no world loaded unloads the world")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    directory.write_file("other.scene.json", k_level);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(runtime::load_scene(*fixture.engine.scenes, std::filesystem::path{"other.scene.json"}) != nullptr);
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    REQUIRE_FALSE(save->world().has_value());

    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    REQUIRE(fixture.engine.saves->restore(*save));
    CHECK_FALSE(fixture.world().has_world());
    fixture.frame();
    CHECK(fixture.world().layout() == nullptr);
    CHECK(cell_scene_of(fixture, 0) == nullptr);
    CHECK(fixture.engine.scenes->find(core::string_id{"other"}) != nullptr);
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: loading the loaded world again keeps what it and its cells hold")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    runtime::scene* level = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(level != nullptr);
    level->find(core::string_id{"sky"})->transform.set_position(core::math::vec3{0.0f, 0.0f, 42.0f});
    fixture.frame();

    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) == nullptr);
    level = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(level != nullptr);
    CHECK(level->find(core::string_id{"sky"})->transform.get_position().z == doctest::Approx(42.0f));

    // A layout in memory is another world: it starts from its files.
    fixture.world().load_world(row_layout(cell_path));
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) != nullptr);
}

TEST_CASE("world streaming: a cell's kept state keeps the game data version it was written in")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    fixture.engine.saves->set_game_version(1);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    fixture.frame();
    fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::unloaded);

    // A newer game saves the cell it has not visited with the version its state was written in.
    fixture.engine.saves->set_game_version(2);
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    nlohmann::json world = nlohmann::json::parse(*save->world());
    CHECK(world["cells"]["c0"]["game_version"] == 1);
    CHECK_FALSE(world["persistent"].contains("game_version"));

    // Restored and saved again without a visit, it keeps it.
    REQUIRE(fixture.engine.saves->restore(*save));
    fixture.frame();
    const std::optional<runtime::save_document> again = fixture.engine.saves->capture();
    REQUIRE(again.has_value());
    world = nlohmann::json::parse(*again->world());
    CHECK(world["cells"]["c0"]["game_version"] == 1);
    CHECK(world["cells"]["c0"]["removed"] == nlohmann::json::array({"crate"}));
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: a saved world's form is checked as the save is parsed, and an unknown cell is dropped")
{
    const auto save_with = [](const nlohmann::json& world)
    {
        nlohmann::json save = {{"format", "alphaengine.save"}, {"version", 2}, {"scenes", nlohmann::json::array()}};
        save["world"] = world;
        return runtime::save_document::parse(save.dump());
    };
    const nlohmann::json empty_state = {
        {"nodes", nlohmann::json::array()}, {"removed", nlohmann::json::array()}, {"spawned", nlohmann::json::array()}};
    const nlohmann::json layout = nlohmann::json::parse(assets::to_json(row_layout(cell_path)));
    CHECK(save_with({{"reference", "world/row.world.json"}}).has_value());
    CHECK(save_with({{"layout", layout}}).has_value());
    CHECK_FALSE(save_with(nlohmann::json::object()).has_value());
    CHECK_FALSE(save_with({{"reference", "world/row.world.json"}, {"layout", layout}}).has_value());
    CHECK_FALSE(save_with({{"reference", "world/row.world.json"}, {"cells", nlohmann::json::array()}}).has_value());
    CHECK_FALSE(save_with({{"reference", "world/row.world.json"}, {"cells", {{"c0", 3}}}}).has_value());
    CHECK_FALSE(save_with({{"layout", {{"format", "alphaengine.world"}, {"version", 1}, {"cells", 4}}}}).has_value());
    nlohmann::json versioned = empty_state;
    versioned["game_version"] = "one";
    CHECK_FALSE(save_with({{"reference", "world/row.world.json"}, {"cells", {{"c0", versioned}}}}).has_value());

    // A cell the world does not have: the save loads, and the state is dropped as the world starts.
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    const std::optional<runtime::save_document> save =
        save_with({{"reference", "world/row.world.json"}, {"cells", {{"c9", empty_state}, {"c1", empty_state}}}});
    REQUIRE(save.has_value());
    REQUIRE(fixture.engine.saves->restore(*save));
    wait_for(fixture, 0, cell_state::activated);
    const std::optional<runtime::save_document> again = fixture.engine.saves->capture();
    REQUIRE(again.has_value());
    const nlohmann::json world = nlohmann::json::parse(*again->world());
    CHECK_FALSE(world["cells"].contains("c9"));
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: the loaded world asked for again after another keeps what it holds")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    fixture.frame();

    // Another world asked for, then the loaded one again, before an update: the other was never loaded.
    fixture.world().load_world(row_layout(cell_path));
    REQUIRE(fixture.world().load_world("./world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) == nullptr);
}

#if ALPHA_WITH_SCRIPTING
namespace
{
    // A script whose start resets what it keeps, so a state handed over too early, or saved from a fresh start,
    // shows.
    constexpr const char* k_keeper_script = R"(
local keeper = { properties = { value = -1, version_seen = 0 } }

function keeper:on_start()
    self.value = 0
end

function keeper:on_save()
    return { value = self.value }
end

function keeper:on_load(state, version)
    self.value = state.value
    self.version_seen = version
end

return keeper
)";

    // The row with two scripted nodes a save marks in cell 0, "awake" and "sleeper".
    void write_scripted_row(const tests::temporary_directory& directory)
    {
        write_row(directory);
        directory.write_file("scripts/keeper.lua", k_keeper_script);
        const auto keeper = [](int id, const char* name)
        {
            return nlohmann::json{
                {"id", id},
                {"name", name},
                {"parent", nullptr},
                {"active", true},
                {"transform", {{"position", {5, 5, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
                {"components",
                 nlohmann::json::array(
                     {nlohmann::json{{"type", "save"}, {"fields", nlohmann::json::object()}},
                      nlohmann::json{{"type", "lua_behavior"}, {"fields", {{"script", "scripts/keeper.lua"}}}}})}};
        };
        nlohmann::json cell = nlohmann::json::parse(cell_scene(0));
        cell["nodes"].push_back(keeper(2, "awake"));
        cell["nodes"].push_back(keeper(3, "sleeper"));
        directory.write_file(cell_path(0), cell.dump());
    }

    runtime::lua_behavior& keeper_of(streaming_fixture& fixture, const char* name)
    {
        runtime::scene* cell = cell_scene_of(fixture, 0);
        REQUIRE(cell != nullptr);
        runtime::node* owner = cell->find(core::string_id{name});
        REQUIRE(owner != nullptr);
        auto* behaviors = owner->get_component<runtime::behavior_component>();
        REQUIRE(behaviors != nullptr);
        auto* script = behaviors->get_as<runtime::lua_behavior>();
        REQUIRE(script != nullptr);
        return *script;
    }

    float number_of(const runtime::lua_behavior& script, const char* name)
    {
        const std::optional<runtime::field_value> value = script.property(name);
        const float* number = value.has_value() ? std::get_if<float>(&*value) : nullptr;
        REQUIRE(number != nullptr);
        return *number;
    }
} // namespace

TEST_CASE("world streaming: a cell's scripts keep their state over unloads, started or not")
{
    tests::temporary_directory directory;
    write_scripted_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    fixture.frame();
    REQUIRE(keeper_of(fixture, "awake").set_property("value", 5.0f));
    REQUIRE(keeper_of(fixture, "sleeper").set_property("value", 7.0f));
    // The sleeper is set inactive: as the cell loads again its script waits, unstarted, with its state.
    cell_scene_of(fixture, 0)->find(core::string_id{"sleeper"})->set_active(false);
    fixture.frame();

    for (int cycle = 0; cycle < 3; ++cycle)
    {
        CAPTURE(cycle);
        fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
        wait_for(fixture, 0, cell_state::unloaded);
        fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
        wait_for(fixture, 0, cell_state::activated);
        fixture.frame();
        CHECK(number_of(keeper_of(fixture, "awake"), "value") == 5.0f);
        CHECK_FALSE(cell_scene_of(fixture, 0)->find(core::string_id{"sleeper"})->is_active());
    }
    cell_scene_of(fixture, 0)->find(core::string_id{"sleeper"})->set_active(true);
    fixture.frame();
    CHECK(number_of(keeper_of(fixture, "sleeper"), "value") == 7.0f);
}

TEST_CASE("world streaming: a save taken before a cell's scripts start holds their restored state and its version")
{
    tests::temporary_directory directory;
    write_scripted_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    fixture.engine.saves->set_game_version(1);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    fixture.frame();
    REQUIRE(keeper_of(fixture, "awake").set_property("value", 5.0f));
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());

    // A newer game restores it, and saves again before the cell's scripts have started (streaming runs while the
    // game is paused, the scripts' updates do not).
    fixture.engine.saves->set_game_version(2);
    REQUIRE(fixture.engine.saves->restore(*save));
    fixture.engine.world->update();
    for (int frame = 0; frame < 2000 && fixture.state(0) != cell_state::activated; ++frame)
    {
        fixture.engine.io->serve_pending();
        fixture.engine.world->update();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(fixture.state(0) == cell_state::activated);
    const std::optional<runtime::save_document> paused = fixture.engine.saves->capture();
    REQUIRE(paused.has_value());
    const nlohmann::json world = nlohmann::json::parse(*paused->world());
    const nlohmann::json& nodes = world["cells"]["c0"]["nodes"];
    const auto awake =
        std::find_if(nodes.begin(), nodes.end(), [](const nlohmann::json& entry) { return entry["key"] == "awake"; });
    REQUIRE(awake != nodes.end());
    const nlohmann::json& object = (*awake)["objects"][0];
    CHECK(object["state"]["value"] == 5);
    CHECK(object["game_version"] == 1);

    // Started, the script takes it, migrated from the version it was written in.
    fixture.frame();
    CHECK(number_of(keeper_of(fixture, "awake"), "value") == 5.0f);
    CHECK(number_of(keeper_of(fixture, "awake"), "version_seen") == 1.0f);
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: a level whose start loads the world a restore asked for keeps the restored state")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    directory.write_file("scripts/boot.lua", R"(
local boot = {}

function boot:on_start()
    world.load("world/row.world.json")
end

return boot
)");
    directory.write_file("boot.scene.json", R"({"format": "alphaengine.scene", "version": 3, "nodes": [
        {"id": 1, "name": "boot", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "lua_behavior", "fields": {"script": "scripts/boot.lua"}}]}]})");
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(runtime::load_scene(*fixture.engine.scenes, std::filesystem::path{"boot.scene.json"}) != nullptr);
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    fixture.frame();
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    CHECK(save->levels().size() == 1);

    // The boot level loads again, and its start asks for the world the restore asked for.
    REQUIRE(fixture.engine.saves->restore(*save));
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) == nullptr);
    fixture.engine.saves->quit();
}
#endif

#if ALPHA_WITH_SCRIPTING
TEST_CASE("world streaming: a cell's restored script properties outlast unloads while the script waits to start")
{
    tests::temporary_directory directory;
    write_row(directory);
    directory.write_file("scripts/props.lua", R"(
local props = { properties = { value = -1 } }

return props
)");
    nlohmann::json scene = nlohmann::json::parse(cell_scene(0));
    scene["nodes"].push_back(nlohmann::json{
        {"id", 2},
        {"name", "props"},
        {"parent", nullptr},
        {"active", true},
        {"transform", {{"position", {5, 5, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
        {"components",
         nlohmann::json::array(
             {nlohmann::json{{"type", "save"}, {"fields", nlohmann::json::object()}},
              nlohmann::json{{"type", "lua_behavior"}, {"fields", {{"script", "scripts/props.lua"}}}}})}});
    directory.write_file(cell_path(0), scene.dump());
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    fixture.frame();
    const auto props = [&fixture]() -> runtime::lua_behavior&
    {
        runtime::node* owner = cell_scene_of(fixture, 0)->find(core::string_id{"props"});
        REQUIRE(owner != nullptr);
        auto* script = owner->get_component<runtime::behavior_component>()->get_as<runtime::lua_behavior>();
        REQUIRE(script != nullptr);
        return *script;
    };
    REQUIRE(props().set_property("value", 7.0f));
    cell_scene_of(fixture, 0)->find(core::string_id{"props"})->set_active(false);
    fixture.frame();

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        CAPTURE(cycle);
        fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
        wait_for(fixture, 0, cell_state::unloaded);
        fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
        wait_for(fixture, 0, cell_state::activated);
    }
    cell_scene_of(fixture, 0)->find(core::string_id{"props"})->set_active(true);
    fixture.frame();
    const std::optional<runtime::field_value> value = props().property("value");
    REQUIRE(value.has_value());
    REQUIRE(std::get_if<float>(&*value) != nullptr);
    CHECK(*std::get_if<float>(&*value) == 7.0f);
}

namespace
{
    constexpr const char* k_boot_scene = R"({"format": "alphaengine.scene", "version": 3, "nodes": [
        {"id": 1, "name": "boot", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "lua_behavior", "fields": {"script": "scripts/boot.lua"}}]}]})";

    constexpr const char* k_boot_script = R"(
local boot = {}

function boot:on_start()
    world.load("world/row.world.json")
end

return boot
)";
} // namespace

TEST_CASE("world streaming: a restart through a level that loads the world again starts it from its files")
{
    tests::temporary_directory directory;
    write_saved_row(directory);
    directory.write_file("scripts/boot.lua", k_boot_script);
    directory.write_file("boot.scene.json", k_boot_scene);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(runtime::load_scene(*fixture.engine.scenes, std::filesystem::path{"boot.scene.json"}) != nullptr);
    wait_for(fixture, 0, cell_state::activated);
    runtime::scene* cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    cell->destroy_node(*cell->find(core::string_id{"crate"}));
    fixture.frame();
    fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::unloaded);

    // The player dies: the boot level loads again as a single load, which takes the world's persistent level, and
    // its start loads the world before the streamer has noticed it ended.
    REQUIRE(runtime::load_scene(*fixture.engine.scenes, std::filesystem::path{"boot.scene.json"}) != nullptr);
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::activated);
    cell = cell_scene_of(fixture, 0);
    REQUIRE(cell != nullptr);
    CHECK(cell->find(core::string_id{"crate"}) != nullptr);
}

TEST_CASE("world streaming: a restore keeps its state when a level loads the same world by another spelling")
{
    for (const bool by_guid : {false, true})
    {
        CAPTURE(by_guid);
        tests::temporary_directory directory;
        write_saved_row(directory);
        directory.write_file("scripts/boot.lua", k_boot_script);
        directory.write_file("boot.scene.json", k_level);
        assets::asset_database database{directory.path()};
        streaming_fixture fixture;
        core::default_vfs().mount_directory(directory.path(), {}, false);
        database.scan();
        fixture.world().set_asset_database(&database);
        fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
        REQUIRE(runtime::load_scene(*fixture.engine.scenes, std::filesystem::path{"boot.scene.json"}) != nullptr);
        const std::optional<core::guid> id = database.guid_of("world/row.world.json");
        REQUIRE(id.has_value());
        REQUIRE(fixture.world().load_world(by_guid ? id->to_string() : std::string{"./world/row.world.json"}));
        wait_for(fixture, 0, cell_state::activated);
        runtime::scene* cell = cell_scene_of(fixture, 0);
        REQUIRE(cell != nullptr);
        cell->destroy_node(*cell->find(core::string_id{"crate"}));
        fixture.frame();
        const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
        REQUIRE(save.has_value());

        // The boot level, loaded again by the restore, now loads the world by its path as it starts.
        directory.write_file("boot.scene.json", k_boot_scene);
        REQUIRE(fixture.engine.saves->restore(*save));
        wait_for(fixture, 0, cell_state::activated);
        cell = cell_scene_of(fixture, 0);
        REQUIRE(cell != nullptr);
        CHECK(cell->find(core::string_id{"crate"}) == nullptr);
        fixture.engine.saves->quit();
        fixture.world().set_asset_database(nullptr);
    }
}
#endif

namespace
{
    std::string fine_path(int index)
    {
        return "world/fine_" + std::to_string(index) + ".scene.json";
    }

    // The row on a coarse grid that loads 25 m out, two cells at most, beside a row of fine cells along y = 10 to
    // 20 on a grid that loads 1 m out.
    assets::world_layout two_grids(const tests::temporary_directory& directory)
    {
        for (int index = 0; index < 4; ++index)
        {
            directory.write_file(cell_path(index), cell_scene(index));
            directory.write_file(fine_path(index), cell_scene(10 + index));
        }
        assets::world_layout layout = row_layout(cell_path);
        layout.grids = {{.name = "coarse", .cell_size = 10.0f, .loading_range = 25.0f, .max_loaded_cells = 2},
                        {.name = "fine", .cell_size = 10.0f, .loading_range = 1.0f}};
        for (assets::world_cell& cell : layout.cells)
        {
            cell.grid = "coarse";
        }
        for (int index = 0; index < 4; ++index)
        {
            const double x = 10.0 * index;
            layout.cells.push_back({.name = "f" + std::to_string(index),
                                    .scene = fine_path(index),
                                    .grid = "fine",
                                    .min = core::math::dvec3{x, 10.0, 0.0},
                                    .max = core::math::dvec3{x + 10.0, 20.0, 10.0}});
        }
        return layout;
    }
} // namespace

TEST_CASE("world streaming: each grid loads its cells by its own range and holds its own limit")
{
    tests::temporary_directory directory;
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(two_grids(directory));

    // From inside c0: the coarse grid reaches all four cells, 25 m out, and loads the nearest two, its limit; the
    // fine row is 5 m away, past its 1 m range.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 100.0f);
    for (int frame = 0; frame < 50; ++frame)
    {
        fixture.frame();
        REQUIRE(fixture.world().stats().grids.size() == 2);
        const runtime::grid_streaming_stats& coarse = fixture.world().stats().grids[0];
        CHECK(coarse.loaded + coarse.pending <= 2);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.state(2) == cell_state::unloaded);
    CHECK(fixture.state(4) == cell_state::unloaded);
    CHECK(fixture.world().cells()[2].gap == doctest::Approx(-10.0f));
    CHECK(fixture.world().cells()[4].grid == 1);
    CHECK(fixture.world().cells()[4].gap == doctest::Approx(4.0f));
    const runtime::world_streaming_stats& stats = fixture.world().stats();
    CHECK(stats.grids[0].name == "coarse");
    CHECK(stats.grids[0].loaded == 2);
    CHECK(stats.grids[1].name == "fine");
    CHECK(stats.grids[1].loaded == 0);

    // Into f0: the fine grid loads it alone; the coarse grid keeps its two.
    fixture.move_to(core::math::vec3{5.0f, 15.0f, 5.0f});
    fixture.settle();
    CHECK(fixture.state(4) == cell_state::activated);
    CHECK(fixture.state(5) == cell_state::unloaded);
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.world().stats().grids[1].loaded == 1);
    CHECK(fixture.world().stats().grids[0].loaded == 2);
    CHECK(fixture.world().stats().loaded == 3);
}

TEST_CASE("world streaming: a world file of version 1 streams on one grid, main, by the sources' radii")
{
    tests::temporary_directory directory;
    for (int index = 0; index < 4; ++index)
    {
        directory.write_file(cell_path(index), cell_scene(index));
    }
    std::string text = R"({"format": "alphaengine.world", "version": 1, "cell_size": 10,
        "streaming": {"unload_margin": 8, "max_loaded_cells": 8, "budget_ms": 100}, "cells": [)";
    for (int index = 0; index < 4; ++index)
    {
        text += index > 0 ? ", " : "";
        text += R"({"name": "c)";
        text += std::to_string(index);
        text += R"(", "scene": ")";
        text += cell_path(index);
        text += R"(", "bounds": {"min": [)";
        text += std::to_string(10 * index);
        text += R"(, 0, 0], "max": [)";
        text += std::to_string(10 * index + 10);
        text += R"(, 10, 10]}})";
    }
    text += "]}";
    directory.write_file("world/old.world.json", text);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/old.world.json"));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 6.0f);
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.state(2) == cell_state::unloaded);
    REQUIRE(fixture.world().stats().grids.size() == 1);
    CHECK(fixture.world().stats().grids[0].name == assets::k_main_grid);
    CHECK(fixture.world().stats().grids[0].loaded == 2);
}

TEST_CASE("world streaming: a cell 100 km from the origin loads by its exact distance from a source")
{
    tests::temporary_directory directory;
    directory.write_file(cell_path(0), cell_scene(0));
    assets::world_layout layout;
    layout.streaming.unload_margin = 0.0f;
    layout.streaming.budget_ms = 100.0f;
    layout.cells.push_back({.name = "c0",
                            .scene = cell_path(0),
                            .min = core::math::dvec3{100000.37, 0.0, 0.0},
                            .max = core::math::dvec3{100010.37, 10.0, 10.0}});
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(std::move(layout));

    // 4 mm short of the box: a 3 mm radius falls short of it, a 5 mm one reaches it.
    runtime::node* source = fixture.source.get();
    REQUIRE(source != nullptr);
    source->transform.set_position(core::math::dvec3{100000.366, 5.0, 5.0});
    source->get_component<runtime::streaming_source_component>()->radius = 0.003f;
    fixture.engine.scenes->propagate_transforms();
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::unloaded);
    CHECK(fixture.world().cells()[0].gap == doctest::Approx(0.001f).epsilon(0.05));
    source->get_component<runtime::streaming_source_component>()->radius = 0.005f;
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
}

namespace
{
    // Whether cell @p index's scene is loaded and enabled.
    bool cell_enabled(streaming_fixture& fixture, int index)
    {
        runtime::scene* cell = fixture.engine.scenes->find(core::string_id{"world:c" + std::to_string(index)});
        return cell != nullptr && fixture.engine.scenes->is_enabled(*cell);
    }

    // Checks that cells 0 to 3 are activated or loaded and disabled as @p activated says.
    void check_activation(streaming_fixture& fixture, const std::array<bool, 4>& activated)
    {
        for (int index = 0; index < 4; ++index)
        {
            CAPTURE(index);
            const cell_state expected =
                activated[static_cast<std::size_t>(index)] ? cell_state::activated : cell_state::loaded;
            CHECK(fixture.state(static_cast<std::size_t>(index)) == expected);
            CHECK(fixture.scene_loaded(index));
            CHECK(cell_enabled(fixture, index) == activated[static_cast<std::size_t>(index)]);
        }
    }
} // namespace

TEST_CASE("world streaming: a cell within loading range only is loaded and disabled, and enabled as the source nears")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.grids = {{.name = "main", .loading_range = 25.0f, .activation_range = 6.0f}};
    fixture.world().load_world(std::move(layout));

    // From inside c0: every cell is within 25 m and loads; c0 and c1, within 6 m, run, c2 and c3 wait disabled.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
    fixture.settle();
    check_activation(fixture, {true, true, false, false});
    CHECK(fixture.world().cells()[2].activation_gap == doctest::Approx(9.0f));
    CHECK(fixture.world().stats().loaded == 4);
    CHECK(fixture.world().stats().activated == 2);
    CHECK(fixture.world().stats().grids[0].activated == 2);

    // Into c1: c2, 5 m away, is enabled.
    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f});
    fixture.settle();
    check_activation(fixture, {true, true, true, false});

    // Into c3: c0 is 25 m away and c1 15 m, past 6 m and the 8 m margin: both are disabled again, and stay loaded.
    fixture.move_to(core::math::vec3{35.0f, 5.0f, 5.0f});
    fixture.settle();
    check_activation(fixture, {false, false, true, true});
    CHECK(fixture.world().stats().cells_unloaded == 0);
}

TEST_CASE("world streaming: a source's activation radius activates the cells within it alone")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(row_layout(cell_path));
    runtime::node* source = fixture.source.get();
    REQUIRE(source != nullptr);
    source->get_component<runtime::streaming_source_component>()->activation_radius = 6.0f;
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 25.0f);
    fixture.settle();
    check_activation(fixture, {true, true, false, false});

    // Without it, every cell the source loads runs.
    source->get_component<runtime::streaming_source_component>()->activation_radius = -1.0f;
    fixture.settle();
    check_activation(fixture, {true, true, true, true});
}

TEST_CASE("world streaming: a loaded cell, disabled, draws its HLOD until it is activated")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = cooked_row_layout(directory);
    layout.grids = {{.name = "main", .loading_range = 25.0f, .activation_range = 2.0f}};
    fixture.world().load_world(std::move(layout));

    // c1, 5 m away, is loaded but disabled, past the 2 m activation range: its HLOD draws in its place.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
    fixture.settle();
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 1); ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK_FALSE(hlod_shown(fixture, 0));
    CHECK(fixture.state(1) == cell_state::loaded);
    CHECK(hlod_shown(fixture, 1));

    // Into c1: it is enabled and its HLOD goes in the same update.
    fixture.move_to(core::math::vec3{11.0f, 5.0f, 5.0f});
    fixture.frame();
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK_FALSE(hlod_shown(fixture, 1));

    // Back to 11 m from it, past 2 m and the 8 m margin, within the 12 m HLOD distance: it is disabled once its
    // HLOD is read, which draws in the same update.
    fixture.move_to(core::math::vec3{-1.0f, 5.0f, 5.0f});
    for (int frame = 0; frame < 2000 && fixture.state(1) == cell_state::activated; ++frame)
    {
        fixture.frame();
        CHECK(hlod_shown(fixture, 1) == (fixture.state(1) != cell_state::activated));
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK(fixture.state(1) == cell_state::loaded);
    CHECK(hlod_shown(fixture, 1));
}

TEST_CASE(
    "world streaming: at the cell limit the higher-priority source's cells load, and take the place of lower ones")
{
    // The same with HLODs: a cell evicted within reach of the lower source draws none, and does not wait for one.
    for (const bool cooked : {false, true})
    {
        CAPTURE(cooked);
        tests::temporary_directory directory;
        write_row(directory);
        streaming_fixture fixture;
        core::default_vfs().mount_directory(directory.path(), {}, false);
        assets::world_layout layout = cooked ? cooked_row_layout(directory) : row_layout(cell_path);
        layout.streaming.max_loaded_cells = 1;
        fixture.world().load_world(std::move(layout));

        // The player in c0 at priority 0, a node-less source in c3 at priority 5: one cell fits, and it is c3, though
        // the player stands as near to its own.
        fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);
        const runtime::streaming_source_id lookout =
            fixture.world().add_source(core::math::dvec3{35.0, 5.0, 5.0}, {.radius = 1.0f, .priority = 5});
        fixture.settle();
        CHECK(fixture.state(3) == cell_state::activated);
        CHECK(fixture.state(0) == cell_state::unloaded);
        CHECK(fixture.world().cells()[3].priority == 5);
        CHECK(fixture.world().cells()[0].priority == 0);
        CHECK(fixture.world().stats().sources == 2);
        // c3's HLOD, read as the cell loaded, is dropped once it runs, so its eviction below has none at hand.
        for (int frame = 0; frame < 2000 && fixture.world().cells()[3].hlod != cell_state::unloaded; ++frame)
        {
            fixture.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        CHECK(fixture.world().cells()[3].hlod == cell_state::unloaded);

        // The player raised above it: c0 takes c3's place, which only the lower source reaches.
        runtime::node* player = fixture.source.get();
        REQUIRE(player != nullptr);
        player->get_component<runtime::streaming_source_component>()->priority = 10;
        fixture.settle();
        CHECK(fixture.state(0) == cell_state::activated);
        CHECK(fixture.state(3) == cell_state::unloaded);

        // Equal priorities: what is loaded stays, and the other waits.
        REQUIRE(fixture.world().set_source_settings(lookout, {.radius = 1.0f, .priority = 10}));
        fixture.settle();
        CHECK(fixture.state(0) == cell_state::activated);
        CHECK(fixture.state(3) == cell_state::unloaded);
    }
}

TEST_CASE("world streaming: a cell whose HLOD the HLOD limit holds back unloads without it, freeing its grid's slot")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = cooked_row_layout(directory);
    layout.streaming.max_loaded_cells = 1;
    layout.streaming.max_loaded_hlods = 1;
    fixture.world().load_world(std::move(layout));

    // In c0, with c1's HLOD, within the HLOD distance, holding the one HLOD allowed.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);
    fixture.settle();
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 1); ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(hlod_shown(fixture, 1));
    CHECK(fixture.state(0) == cell_state::activated);

    // Into c2: c0 leaves within the HLOD distance and the margin, but its HLOD cannot be read while c1's, which no
    // cell draws in its place, holds the limit; c0 unloads without it, and c2 takes the grid's one slot.
    fixture.move_to(core::math::vec3{25.0f, 5.0f, 5.0f}, 1.0f);
    wait_for(fixture, 2, cell_state::activated);
    CHECK(fixture.state(0) == cell_state::unloaded);
    CHECK(fixture.world().stats().hlods <= 1);
}

TEST_CASE("world streaming: a cell activated beyond its loading reach and the margin unloads, then draws its HLOD")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    // Cells run out to 60 m but load out to the source's 40 m alone, and their HLODs draw out to 100 m.
    assets::world_layout layout = cooked_row_layout(directory);
    layout.grids = {{.name = "main", .cell_size = 10.0f, .activation_range = 60.0f}};
    layout.streaming.hlod_distance = 100.0f;
    fixture.world().load_world(std::move(layout));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 40.0f);
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    // Its HLOD, read as the cell loaded, is dropped once it runs.
    for (int frame = 0; frame < 2000 && fixture.world().cells()[0].hlod != cell_state::unloaded; ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(fixture.world().cells()[0].hlod == cell_state::unloaded);

    // 50 m from c0: past its loading reach and the margin, within its activation reach. stream_hlods does not read
    // the HLOD of a cell it sees as staying activated, so the cell waits a single update for one: it unloads, and
    // its HLOD then draws in its place.
    fixture.move_to(core::math::vec3{-50.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::unloaded);
    for (int frame = 0; frame < 2000 && !hlod_shown(fixture, 0); ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK(hlod_shown(fixture, 0));
}

TEST_CASE("world streaming: a source with no node streams cells as a node does, and stops when removed")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.world().load_world(row_layout(cell_path));
    // The player far from every cell, so that it loads none and keeps the world streaming.
    fixture.move_to(core::math::vec3{500.0f, 5.0f, 5.0f}, 1.0f);

    const runtime::streaming_source_id id = fixture.world().add_source(core::math::dvec3{25.0, 5.0, 5.0});
    CHECK(id != 0);
    REQUIRE(fixture.world().set_source_settings(id, {.radius = 1.0f}));
    fixture.settle();
    CHECK(fixture.state(2) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::unloaded);

    REQUIRE(fixture.world().move_source(id, core::math::dvec3{35.0, 5.0, 5.0}));
    fixture.settle();
    CHECK(fixture.state(3) == cell_state::activated);

    // Removed, it reaches nothing more: past the margin from the player alone, its cells unload.
    REQUIRE(fixture.world().remove_source(id));
    CHECK_FALSE(fixture.world().remove_source(id));
    CHECK_FALSE(fixture.world().move_source(id, core::math::dvec3{}));
    fixture.settle();
    CHECK(fixture.state(2) == cell_state::unloaded);
    CHECK(fixture.state(3) == cell_state::unloaded);
    CHECK(fixture.world().stats().sources == 1);
}

TEST_CASE("world streaming: the active camera streams cells where the world asks for it")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = row_layout(cell_path);
    layout.streaming.camera_radius = 1.0f;
    fixture.world().load_world(std::move(layout));
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 1.0f);

    // A camera in c3, its pose in the render world at the last extraction.
    runtime::node& eye = fixture.engine.scenes->persistent_scene().create_node(core::string_id{"eye"});
    eye.add_component(runtime::camera_component{std::make_unique<rendering_engine::perspective_camera>(1.0f, 1.5f)});
    eye.transform.set_position(core::math::dvec3{35.0, 5.0, 5.0});
    fixture.engine.scenes->propagate_transforms();
    runtime::extract_render_proxies(*fixture.engine.scenes);
    fixture.settle();
    CHECK(fixture.state(0) == cell_state::activated);
    CHECK(fixture.state(3) == cell_state::activated);
    CHECK(fixture.state(1) == cell_state::unloaded);
    CHECK(fixture.world().stats().sources == 2);
}

TEST_CASE("world streaming: a world edited as one and partitioned streams as one written cell by cell")
{
    tests::temporary_directory directory;
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    // Four crates along x, one per 10 m cell of the props grid, and a sky always loaded.
    for (int index = 0; index < 5; ++index)
    {
        const std::string guid = "abcdef0000000000000000000000000" + std::to_string(index);
        const bool sky = index == 4;
        const std::string x = std::to_string(10 * index + 5);
        directory.write_file(
            "world/objects.objects/" + guid + ".object.json",
            R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + guid + R"(", "order": )" +
                std::to_string(index) + R"(, "nodes": [{"id": 1, "name": ")" +
                (sky ? std::string{"sky"} : "crate_" + std::to_string(index)) +
                R"(", "parent": null, "active": true, "transform": {"position": [)" + (sky ? "0" : x) +
                R"(, 5, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}, "components": [{"type": "world_object", "fields": )" +
                (sky ? R"({"always_loaded": true})" : R"({"grid": "props"})") + "}]}]}");
    }
    assets::world_layout layout;
    layout.objects = "world/objects.scene.json";
    layout.streaming.unload_margin = 8.0f;
    layout.streaming.budget_ms = 100.0f;
    layout.grids = {{.name = "props", .cell_size = 10.0f}};
    directory.write_file("world/main.world.json", assets::to_json(layout));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/main.world.json", {}, &error), error);

    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/main.world.json"));
    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f}, 1.0f);
    fixture.settle();
    REQUIRE(fixture.world().layout() != nullptr);
    REQUIRE(fixture.world().layout()->cells.size() == 4);
    CHECK(fixture.world().layout()->cells[1].name == "props_1_0");
    CHECK(fixture.state(1) == cell_state::activated);
    CHECK(fixture.state(0) == cell_state::unloaded);
    runtime::scene* cell = fixture.engine.scenes->find(core::string_id{"world:props_1_0"});
    REQUIRE(cell != nullptr);
    CHECK(cell->root.find(core::string_id{"crate_1"}) != nullptr);
    // The always-loaded sky is the persistent level.
    runtime::scene* level = fixture.engine.scenes->find(core::string_id{"persistent_level"});
    REQUIRE(level != nullptr);
    CHECK(level->root.find(core::string_id{"sky"}) != nullptr);
}

namespace
{
    // A scene of one node named @p name, marked for save games.
    std::string single_node_scene(const std::string& name)
    {
        return R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1, "name": ")" + name +
               R"(", "parent": null, "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "save", "fields": {}}]}]})";
    }

    // The row with two data layers, "night" (unloaded as the world starts) and "quest" (activated): every cell has
    // a part of "night" holding a lamp; cell 1 is of parts alone, its "quest" part holding a bridge.
    void write_layered_row(const tests::temporary_directory& directory)
    {
        write_row(directory);
        assets::world_layout layout = row_layout(cell_path);
        layout.persistent_level = "world/level.scene.json";
        layout.data_layers = {{.name = "night", .initial_state = assets::data_layer_state::unloaded},
                              {.name = "quest", .initial_state = assets::data_layer_state::activated}};
        for (int index = 0; index < 4; ++index)
        {
            const std::string lamp = "world/cell_" + std::to_string(index) + "__night.scene.json";
            directory.write_file(lamp, single_node_scene("lamp_" + std::to_string(index)));
            layout.cells[static_cast<std::size_t>(index)].parts.push_back({"night", lamp});
        }
        layout.cells[1].scene.clear();
        directory.write_file("world/cell_1__quest.scene.json", single_node_scene("bridge"));
        layout.cells[1].parts.push_back({"quest", "world/cell_1__quest.scene.json"});
        directory.write_file("world/row.world.json", assets::to_json(layout));
    }

    runtime::scene* part_scene(streaming_fixture& fixture, int index, const std::string& layers)
    {
        return fixture.engine.scenes->find(core::string_id{"world:c" + std::to_string(index) + ":" + layers});
    }

    // Runs frames until @p done holds, a bounded wait on the I/O thread and the job pool.
    void wait_until(streaming_fixture& fixture, const std::function<bool()>& done)
    {
        for (int frame = 0; frame < 2000 && !done(); ++frame)
        {
            fixture.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        REQUIRE(done());
    }
} // namespace

TEST_CASE("world streaming: a data layer's parts stay out while it is unloaded and stream in, in reach, when activated")
{
    tests::temporary_directory directory;
    write_layered_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    std::vector<runtime::data_layer_streamed> seen;
    const core::subscription subscription = fixture.engine.events->subscribe<runtime::data_layer_streamed>(
        [&seen](const runtime::data_layer_streamed& event) { seen.push_back(event); });

    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_for(fixture, 0, cell_state::activated);
    fixture.settle();
    CHECK(fixture.world().layer_state("night") == assets::data_layer_state::unloaded);
    CHECK(part_scene(fixture, 0, "night") == nullptr);
    CHECK_FALSE(fixture.world().layer_state("day").has_value());
    CHECK_FALSE(fixture.world().set_layer_state("day", assets::data_layer_state::activated));

    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::activated));
    wait_until(fixture, [&seen] { return !seen.empty(); });
    runtime::scene* lamp = part_scene(fixture, 0, "night");
    REQUIRE(lamp != nullptr);
    CHECK(lamp->find(core::string_id{"lamp_0"}) != nullptr);
    CHECK(fixture.engine.scenes->is_enabled(*lamp));
    CHECK(fixture.world().owns(*lamp));
    // Only the cells within reach: the far cells' lamps stay out.
    CHECK(part_scene(fixture, 2, "night") == nullptr);
    CHECK(part_scene(fixture, 3, "night") == nullptr);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].name == "night");
    CHECK(seen[0].state == assets::data_layer_state::activated);
    CHECK(fixture.world().stats().parts_activated >= 1);

    // Loaded: in, but disabled.
    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::loaded));
    wait_until(fixture, [&seen] { return seen.size() == 2; });
    lamp = part_scene(fixture, 0, "night");
    REQUIRE(lamp != nullptr);
    CHECK_FALSE(fixture.engine.scenes->is_enabled(*lamp));
    CHECK(seen[1].state == assets::data_layer_state::loaded);

    // Unloaded: out again.
    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::unloaded));
    wait_until(fixture, [&seen] { return seen.size() == 3; });
    CHECK(part_scene(fixture, 0, "night") == nullptr);
    CHECK(fixture.world().stats().parts == 0);
}

TEST_CASE("world streaming: a cell of parts alone streams as any cell, its parts following it in and out")
{
    tests::temporary_directory directory;
    write_layered_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    fixture.settle();
    CHECK(part_scene(fixture, 1, "quest") == nullptr);

    fixture.move_to(core::math::vec3{15.0f, 5.0f, 5.0f});
    wait_for(fixture, 1, cell_state::activated);
    wait_until(fixture, [&fixture] { return part_scene(fixture, 1, "quest") != nullptr; });
    runtime::scene* bridge = part_scene(fixture, 1, "quest");
    CHECK(bridge->find(core::string_id{"bridge"}) != nullptr);
    CHECK(fixture.engine.scenes->is_enabled(*bridge));
    // The cell's own scene is empty.
    runtime::scene* own = cell_scene_of(fixture, 1);
    REQUIRE(own != nullptr);
    CHECK(own->source_path().empty());

    fixture.move_to(core::math::vec3{100.0f, 5.0f, 5.0f});
    wait_for(fixture, 1, cell_state::unloaded);
    fixture.frame();
    CHECK(part_scene(fixture, 1, "quest") == nullptr);
}

TEST_CASE("world streaming: a loaded cell's parts wait disabled while the cell does, whatever their layers' state")
{
    tests::temporary_directory directory;
    write_layered_row(directory);
    assets::world_layout layout =
        *assets::parse_world_layout(tests::read_file(directory.path() / "world/row.world.json"));
    layout.grids = {{.name = "main", .cell_size = 10.0f, .loading_range = 20.0f, .activation_range = 1.0f}};
    directory.write_file("world/row.world.json", assets::to_json(layout));
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::activated));
    wait_for(fixture, 0, cell_state::activated);
    wait_for(fixture, 2, cell_state::loaded);
    wait_until(fixture,
               [&fixture]
               { return part_scene(fixture, 0, "night") != nullptr && part_scene(fixture, 2, "night") != nullptr; });
    CHECK(fixture.engine.scenes->is_enabled(*part_scene(fixture, 0, "night")));
    CHECK_FALSE(fixture.engine.scenes->is_enabled(*part_scene(fixture, 2, "night")));
}

TEST_CASE("world streaming: a save keeps each data layer's state and what a part holds, which a restore brings back")
{
    tests::temporary_directory directory;
    write_layered_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::activated));
    REQUIRE(fixture.world().set_layer_state("quest", assets::data_layer_state::unloaded));
    wait_until(fixture, [&fixture] { return part_scene(fixture, 0, "night") != nullptr; });
    runtime::scene* lamp = part_scene(fixture, 0, "night");
    lamp->find(core::string_id{"lamp_0"})->transform.set_position(core::math::vec3{0.0f, 0.0f, 7.0f});
    fixture.frame();

    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());
    REQUIRE(save->world().has_value());
    const nlohmann::json section = nlohmann::json::parse(*save->world());
    CHECK(section["layers"]["night"] == "activated");
    CHECK(section["layers"]["quest"] == "unloaded");
    CHECK(section["cells"].contains("c0:night"));

    fixture.world().unload_world();
    fixture.frame();
    REQUIRE(fixture.engine.saves->restore(*save));
    CHECK(fixture.world().layer_state("night") == assets::data_layer_state::activated);
    wait_until(fixture, [&fixture] { return part_scene(fixture, 0, "night") != nullptr; });
    CHECK(fixture.world().layer_state("quest") == assets::data_layer_state::unloaded);
    lamp = part_scene(fixture, 0, "night");
    CHECK(lamp->find(core::string_id{"lamp_0"})->transform.get_position().z == doctest::Approx(7.0f));
    fixture.engine.saves->quit();
}

TEST_CASE("world streaming: a data layer set before its world starts is announced once it has settled")
{
    tests::temporary_directory directory;
    write_layered_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    std::vector<runtime::data_layer_streamed> seen;
    const core::subscription subscription = fixture.engine.events->subscribe<runtime::data_layer_streamed>(
        [&seen](const runtime::data_layer_streamed& event) { seen.push_back(event); });

    // Set on the same frame as the load, before the world has started.
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::activated));
    CHECK(fixture.world().layer_state("night") == assets::data_layer_state::activated);
    wait_until(fixture, [&seen] { return !seen.empty(); });
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].name == "night");
    CHECK(seen[0].state == assets::data_layer_state::activated);
    CHECK(part_scene(fixture, 0, "night") != nullptr);
    // A layer left at its initial state is not announced.
    fixture.settle();
    CHECK(seen.size() == 1);
}

TEST_CASE("world streaming: a restore's data layer states survive the same world loaded again before it starts")
{
    tests::temporary_directory directory;
    write_layered_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.engine.saves->init(fixture.engine.services(), directory.path() / "saves");
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    REQUIRE(fixture.world().set_layer_state("night", assets::data_layer_state::activated));
    wait_until(fixture, [&fixture] { return part_scene(fixture, 0, "night") != nullptr; });
    const std::optional<runtime::save_document> save = fixture.engine.saves->capture();
    REQUIRE(save.has_value());

    fixture.world().unload_world();
    fixture.frame();
    REQUIRE(fixture.engine.saves->restore(*save));
    // A level's on_start loading the world it belongs to, before the restored world has started.
    REQUIRE(fixture.world().load_world("world/row.world.json"));
    wait_until(fixture, [&fixture] { return part_scene(fixture, 0, "night") != nullptr; });
    CHECK(fixture.world().layer_state("night") == assets::data_layer_state::activated);
    fixture.engine.saves->quit();
}

#if ALPHA_WITH_PHYSICS
TEST_CASE("world streaming: a streamed terrain's tiles load with their cells, each with a heightfield body of its own")
{
    tests::temporary_directory directory;
    // A 20 m terrain centred on (10, 10), level at half its 8 m height scale, with a heightfield collider,
    // edited as one object of a world of 10 m cells.
    assets::heightmap heights;
    heights.resolution = 9;
    heights.samples.assign(81, 32768);
    const std::vector<std::byte> bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    directory.write_file("terrain/ground.r16", std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    directory.write_file(
        "world/objects.objects/0123456789abcdef0123456789abcdef.object.json",
        R"({"format": "alphaengine.scene.object", "version": 4, "guid": "0123456789abcdef0123456789abcdef",
            "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
            "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {}},
                           {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                          "height_scale": 8}},
                           {"type": "collider", "fields": {"shape": "heightfield"}}]}]})");
    assets::world_layout layout;
    layout.objects = "world/objects.scene.json";
    layout.streaming.unload_margin = 1.0f;
    layout.grids = {{.name = "main", .cell_size = 10.0f}};
    directory.write_file("world/ground.world.json", assets::to_json(layout));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/ground.world.json", {}, &error), error);

    streaming_fixture fixture;
    fixture.engine.physics->init(fixture.engine.events.get(), *fixture.engine.jobs);
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/ground.world.json"));
    const auto ground_at = [&fixture](double x, double y) -> std::optional<double>
    {
        fixture.engine.physics->step(1.0 / 60.0);
        const std::optional<runtime::physics::raycast_hit> hit = fixture.engine.physics->raycast(
            core::math::dray{core::math::dvec3{x, y, 50.0}, core::math::vec3{0.0f, 0.0f, -1.0f}}, 100.0f);
        return hit.has_value() ? std::optional<double>{hit->point.z} : std::nullopt;
    };

    // Standing on the -X, -Y tile, a metre over its ground: its cell, and its body, are in; its neighbour's are not.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f});
    wait_for(fixture, 0, cell_state::activated);
    fixture.settle();
    REQUIRE(fixture.world().cells().size() == 4u);
    CHECK(fixture.state(3) == cell_state::unloaded);
    const std::optional<double> near = ground_at(5.0, 5.0);
    REQUIRE(near.has_value());
    CHECK(*near == doctest::Approx(4.0).epsilon(0.01));
    CHECK_FALSE(ground_at(15.0, 15.0).has_value());

    // Walking to the +X, +Y tile: its body comes with its cell, and the first tile's goes with its.
    fixture.move_to(core::math::vec3{15.0f, 15.0f, 5.0f});
    wait_for(fixture, 3, cell_state::activated);
    wait_for(fixture, 0, cell_state::unloaded);
    const std::optional<double> far = ground_at(15.0, 15.0);
    REQUIRE(far.has_value());
    CHECK(*far == doctest::Approx(4.0).epsilon(0.01));
    CHECK_FALSE(ground_at(5.0, 5.0).has_value());

    fixture.world().unload_world();
    fixture.frame();
    fixture.engine.physics->step(1.0 / 60.0);
    fixture.engine.physics->quit();
}

TEST_CASE("world streaming: a streamed foliage layer's plants, and their colliders, load and unload with their cells")
{
    tests::temporary_directory directory;
    // Two trees, at (5, 5) and (15, 5), of a layer whose trees collide, edited as one object of a world of 10 m cells.
    directory.write_file("foliage/grove.foliage.json", R"({"format": "alphaengine.foliage_layer", "version": 1,
        "cell_size": 8, "collision_layer": 0,
        "types": [{"name": "tree", "levels": [{"mesh": "quad:1x1"}], "collision": {"radius": 0.3, "height": 2}}]})");
    const std::vector<assets::foliage_instance> trees{
        assets::foliage_instance{.position = core::math::vec3{5.0f, 5.0f, 0.0f}},
        assets::foliage_instance{.position = core::math::vec3{15.0f, 5.0f, 0.0f}}};
    const std::vector<std::byte> bytes = assets::encode_foliage(trees);
    directory.write_file("foliage/grove.foliage",
                         std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    directory.write_file("world/objects.scene.json",
                         R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    directory.write_file(
        "world/objects.objects/0123456789abcdef0123456789abcdee.object.json",
        R"({"format": "alphaengine.scene.object", "version": 4, "guid": "0123456789abcdef0123456789abcdee",
            "order": 1, "nodes": [{"id": 1, "name": "grove", "parent": null, "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "world_object", "fields": {}},
                           {"type": "foliage", "fields": {"layer": "foliage/grove.foliage.json",
                                                          "instances": "foliage/grove.foliage"}}]}]})");
    assets::world_layout layout;
    layout.objects = "world/objects.scene.json";
    layout.streaming.unload_margin = 1.0f;
    layout.grids = {{.name = "main", .cell_size = 10.0f}};
    directory.write_file("world/grove.world.json", assets::to_json(layout));
    std::string error;
    REQUIRE_MESSAGE(assets::partition_world_file(directory.path(), "world/grove.world.json", {}, &error), error);

    streaming_fixture fixture;
    fixture.engine.physics->init(fixture.engine.events.get(), *fixture.engine.jobs);
    core::default_vfs().mount_directory(directory.path(), {}, false);
    REQUIRE(fixture.world().load_world("world/grove.world.json"));
    const auto tree_at = [&fixture](double x, double y)
    {
        {
            // The fixture's renderer is never brought up, so the layer's materials, which it logs, are not made;
            // the extraction places its colliders all the same.
            const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
            runtime::extract_render_proxies(*fixture.engine.scenes);
        }
        fixture.engine.physics->step(1.0 / 60.0);
        const std::optional<runtime::physics::raycast_hit> hit = fixture.engine.physics->raycast(
            core::math::dray{core::math::dvec3{x, y, 50.0}, core::math::vec3{0.0f, 0.0f, -1.0f}}, 100.0f);
        return hit.has_value();
    };

    fixture.move_to(core::math::vec3{5.0f, 5.0f, 1.0f});
    wait_for(fixture, 0, cell_state::activated);
    fixture.settle();
    REQUIRE(fixture.world().cells().size() == 2u);
    CHECK(fixture.state(1) == cell_state::unloaded);
    CHECK(tree_at(5.0, 5.0));
    CHECK_FALSE(tree_at(15.0, 5.0));

    fixture.move_to(core::math::vec3{15.0f, 5.0f, 1.0f});
    wait_for(fixture, 1, cell_state::activated);
    wait_for(fixture, 0, cell_state::unloaded);
    CHECK(tree_at(15.0, 5.0));
    CHECK_FALSE(tree_at(5.0, 5.0));

    fixture.world().unload_world();
    fixture.frame();
    fixture.engine.physics->step(1.0 / 60.0);
    fixture.engine.physics->quit();
}
#endif

namespace
{
    // The cooked row with a coarser level of HLOD, drawn out to 60 m: one node over cells 0 and 1, one over 2 and 3.
    assets::world_layout leveled_row_layout(const tests::temporary_directory& directory)
    {
        assets::world_layout layout = cooked_row_layout(directory);
        layout.streaming.hlod_levels = {60.0f};
        for (int node = 0; node < 2; ++node)
        {
            const std::string path = "world/row.hlod/n" + std::to_string(node) + ".scene.json";
            directory.write_file(path, R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1,
                "name": "node", "parent": null, "active": true,
                "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})");
            const double x = 20.0 * node;
            layout.hlod_nodes.push_back(
                assets::world_hlod_node{.level = 1,
                                        .grid = "main",
                                        .min = core::math::dvec3{x, 0.0, 0.0},
                                        .max = core::math::dvec3{x + 20.0, 10.0, 10.0},
                                        .hlod = path,
                                        .cells = {"c" + std::to_string(2 * node), "c" + std::to_string(2 * node + 1)}});
        }
        return layout;
    }

    // Whether a scene of the world named @p name is loaded and drawn.
    bool drawn(streaming_fixture& fixture, const std::string& name)
    {
        const runtime::scene* target = fixture.engine.scenes->find(core::string_id{name});
        return target != nullptr && fixture.engine.scenes->is_enabled(*target);
    }

    // Holds what a frame draws to the rule: a drawn node has no activated cell and no drawn cell HLOD under it.
    void check_nothing_drawn_twice(streaming_fixture& fixture)
    {
        for (int node = 0; node < 2; ++node)
        {
            if (!drawn(fixture, "world:hlod1:" + std::to_string(node)))
            {
                continue;
            }
            for (const int cell : {2 * node, 2 * node + 1})
            {
                CAPTURE(node);
                CAPTURE(cell);
                CHECK(fixture.state(static_cast<std::size_t>(cell)) != cell_state::activated);
                CHECK_FALSE(drawn(fixture, "world:hlod:c" + std::to_string(cell)));
            }
        }
    }
} // namespace

namespace
{
    // The row with a level of HLOD over pairs of cells drawn out to 30 m, and a second over all four out to 60 m.
    assets::world_layout two_level_row_layout(const tests::temporary_directory& directory)
    {
        assets::world_layout layout = leveled_row_layout(directory);
        layout.streaming.hlod_levels = {30.0f, 60.0f};
        const std::string path = "world/row.hlod/top.scene.json";
        directory.write_file(path, R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1,
            "name": "top", "parent": null, "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}}]})");
        layout.hlod_nodes.push_back(assets::world_hlod_node{.level = 2,
                                                            .grid = "main",
                                                            .min = core::math::dvec3{0.0, 0.0, 0.0},
                                                            .max = core::math::dvec3{40.0, 10.0, 10.0},
                                                            .hlod = path,
                                                            .cells = {"c0", "c1", "c2", "c3"}});
        return layout;
    }

    // How many things draw cell @p cell now: itself activated, its HLOD, and each node over it.
    int drawers_of(streaming_fixture& fixture, int cell)
    {
        const std::string name = "c" + std::to_string(cell);
        int count = fixture.state(static_cast<std::size_t>(cell)) == cell_state::activated ? 1 : 0;
        count += drawn(fixture, "world:hlod:" + name) ? 1 : 0;
        const std::vector<assets::world_hlod_node>& nodes = fixture.world().layout()->hlod_nodes;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            if (std::find(nodes[index].cells.begin(), nodes[index].cells.end(), name) != nodes[index].cells.end() &&
                drawn(fixture, "world:hlod" + std::to_string(nodes[index].level) + ":" + std::to_string(index)))
            {
                ++count;
            }
        }
        return count;
    }

    // Holds what a frame draws to the rule: nothing draws a cell twice, and, once settled at @p x, every cell under a
    // node of the coarsest level within its distance is drawn by exactly one thing.
    void check_coverage(streaming_fixture& fixture, float x, bool settled)
    {
        const assets::world_layout& layout = *fixture.world().layout();
        const float farthest = layout.streaming.hlod_levels.back();
        for (int cell = 0; cell < 4; ++cell)
        {
            CAPTURE(x);
            CAPTURE(cell);
            const int drawers = drawers_of(fixture, cell);
            CHECK(drawers <= 1);
            // The coarsest node over the cell, and how far the source is from it.
            float distance = std::numeric_limits<float>::infinity();
            std::uint32_t top = 0;
            for (const assets::world_hlod_node& node : layout.hlod_nodes)
            {
                if (node.level > top &&
                    std::find(node.cells.begin(), node.cells.end(), "c" + std::to_string(cell)) != node.cells.end())
                {
                    top = node.level;
                    const double dx = std::max({node.min.x - x, 0.0, x - node.max.x});
                    distance = static_cast<float>(dx);
                }
            }
            if (settled && distance <= farthest)
            {
                CHECK(drawers == 1);
            }
        }
    }

    // Whether no HLOD of a cell is being read or parsed (one read ahead waits ready for its cell to go).
    bool hlods_read(streaming_fixture& fixture)
    {
        return std::none_of(fixture.world().cells().begin(),
                            fixture.world().cells().end(),
                            [](const runtime::cell_status& status)
                            { return status.hlod == cell_state::reading || status.hlod == cell_state::parsing; });
    }

    // Runs frames until nothing has been on its way in for a few frames in a row.
    void settle_quietly(streaming_fixture& fixture)
    {
        for (int frame = 0, quiet = 0; quiet < 5; ++frame)
        {
            REQUIRE(frame < 2000);
            fixture.frame();
            quiet = fixture.world().stats().pending == 0 && hlods_read(fixture) ? quiet + 1 : 0;
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
    }

    // Runs frames until nothing is on its way in, holding every frame to check_coverage at @p x as settled.
    void settle_checking(streaming_fixture& fixture, float x)
    {
        for (int attempt = 0; attempt < 2000; ++attempt)
        {
            fixture.frame();
            check_coverage(fixture, x, true);
            if (fixture.world().stats().pending == 0 && hlods_read(fixture))
            {
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        FAIL("the world did not settle");
    }

    // How many HLOD scenes of the world, the cells' and the nodes', are loaded or on their way in.
    std::uint32_t hlods_held(streaming_fixture& fixture)
    {
        std::uint32_t count = 0;
        // The cells on their way in, which the pending count holds with the nodes on theirs.
        std::uint32_t cells_pending = 0;
        for (const runtime::cell_status& status : fixture.world().cells())
        {
            count += status.hlod == cell_state::unloaded || status.hlod == cell_state::failed ? 0U : 1U;
            cells_pending += status.state == cell_state::reading || status.state == cell_state::parsing ||
                                     status.state == cell_state::ready
                                 ? 1U
                                 : 0U;
        }
        const std::vector<assets::world_hlod_node>& nodes = fixture.world().layout()->hlod_nodes;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            const std::string name = "world:hlod" + std::to_string(nodes[index].level) + ":" + std::to_string(index);
            count += fixture.engine.scenes->find(core::string_id{name}) != nullptr ? 1U : 0U;
        }
        // The nodes read, parsed or ready, whose scenes do not exist yet.
        REQUIRE(fixture.world().stats().pending >= cells_pending);
        return count + fixture.world().stats().pending - cells_pending;
    }
} // namespace

TEST_CASE("world streaming: every cell within the coarsest level's distance is drawn by exactly one thing")
{
    tests::temporary_directory directory;
    write_row(directory);
    for (const int levels : {1, 2})
    {
        CAPTURE(levels);
        streaming_fixture fixture;
        core::default_vfs().mount_directory(directory.path(), {}, false);
        // A source standing 3 m off the row's end loads with the world: the near node is within its near distance,
        // and the cell beside it beyond the cells' HLOD distance.
        fixture.move_to(core::math::vec3{-3.0f, 5.0f, 5.0f});
        fixture.world().load_world(levels == 1 ? leveled_row_layout(directory) : two_level_row_layout(directory));
        // Teleports, then a walk through the row and back out.
        for (const float x : {-3.0f, 5.0f, 15.0f, 27.0f, 38.0f, 47.0f, 55.0f, 70.0f, -3.0f, 33.0f, 18.0f, 90.0f, 12.0f})
        {
            fixture.move_to(core::math::vec3{x, 5.0f, 5.0f});
            settle_quietly(fixture);
            check_coverage(fixture, x, true);
        }
        // A walk, a metre at a time, each step's reads let finish: every frame of it, the reads' too, draws each
        // cell within the coarsest level's distance exactly once.
        for (int x = 12; x <= 90; ++x)
        {
            fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
            settle_checking(fixture, static_cast<float>(x));
        }
        for (int x = 90; x >= -10; --x)
        {
            fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
            settle_checking(fixture, static_cast<float>(x));
        }
        // A walk that does not wait for its reads never draws a cell twice.
        for (int x = -10; x <= 90; ++x)
        {
            fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
            fixture.frame();
            check_coverage(fixture, static_cast<float>(x), false);
        }
        settle_quietly(fixture);
        check_coverage(fixture, 90.0f, true);
        core::default_vfs().unmount_all();
    }
}

TEST_CASE("world streaming: a coarser level's HLOD stands for its cells from afar, never over what they draw")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.move_to(core::math::vec3{80.0f, 5.0f, 5.0f});
    fixture.world().load_world(leveled_row_layout(directory));
    for (int frame = 0; frame < 2000 && fixture.world().stats().hlod_nodes < 2; ++frame)
    {
        fixture.frame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    // From 80 m both nodes draw, beyond the cells' HLOD distance and within their own; no cell HLOD draws.
    CHECK(fixture.world().stats().hlod_nodes == 2);
    CHECK(fixture.world().stats().hlods == 0);
    check_nothing_drawn_twice(fixture);

    // Walking in, the near node gives way to its cells and their HLODs, never drawing over them.
    for (int x = 80; x >= 5; --x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        fixture.frame();
        check_nothing_drawn_twice(fixture);
    }
    wait_for(fixture, 0, cell_state::activated);
    settle_quietly(fixture);
    check_nothing_drawn_twice(fixture);
    CHECK_FALSE(drawn(fixture, "world:hlod1:0"));
    // The far node, its cells beyond the HLOD distance, still stands for them.
    CHECK(drawn(fixture, "world:hlod1:1"));
    CHECK(fixture.world().owns(*fixture.engine.scenes->find(core::string_id{"world:hlod1:1"})));

    // Walking out again, the near node comes back over its cells once they are out of reach.
    for (int x = 5; x <= 80; ++x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        fixture.frame();
        check_nothing_drawn_twice(fixture);
    }
    settle_quietly(fixture);
    CHECK(drawn(fixture, "world:hlod1:0"));
}

TEST_CASE("world streaming: an activation reach past the HLOD distance opens the node before its cells draw")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    runtime::node* source = fixture.source.get();
    REQUIRE(source != nullptr);
    // Cells load within 20 m and activate within 14 m, past the cells' 12 m HLOD distance, which is where the level
    // 1 nodes give way.
    source->get_component<runtime::streaming_source_component>()->activation_radius = 14.0f;
    fixture.move_to(core::math::vec3{80.0f, 5.0f, 5.0f}, 20.0f);
    fixture.world().load_world(two_level_row_layout(directory));
    settle_quietly(fixture);
    for (int x = 80; x >= -30; --x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        settle_checking(fixture, static_cast<float>(x));
    }
    for (int x = -30; x <= 80; ++x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        settle_checking(fixture, static_cast<float>(x));
    }
}

TEST_CASE("world streaming: a cell activated as it loads, past the HLOD distance, unloads under a node with no hole")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    // Cells load, and with no activation radius activate, within 20 m: past the cells' 12 m HLOD distance and its
    // 8 m margin, so a cell leaving under an opened node has no HLOD of its own from the distance alone.
    fixture.move_to(core::math::vec3{80.0f, 5.0f, 5.0f}, 20.0f);
    fixture.world().load_world(two_level_row_layout(directory));
    settle_quietly(fixture);
    for (int x = 80; x >= -30; --x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        settle_checking(fixture, static_cast<float>(x));
    }
    for (int x = -30; x <= 80; ++x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        settle_checking(fixture, static_cast<float>(x));
    }
}

TEST_CASE("world streaming: a node that fails to load opens into what it covers and is not read again")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    assets::world_layout layout = leveled_row_layout(directory);
    layout.hlod_nodes[1].hlod = "world/row.hlod/missing.scene.json";
    // From 30 m off the row's end, both nodes would stand for their cells; the second cannot.
    fixture.move_to(core::math::vec3{-30.0f, 5.0f, 5.0f});
    fixture.world().load_world(std::move(layout));
    settle_quietly(fixture);
    CHECK(drawn(fixture, "world:hlod1:0"));
    CHECK(fixture.engine.scenes->find(core::string_id{"world:hlod1:1"}) == nullptr);
    // Its cells draw their own HLODs in its place, whatever their distance.
    for (int frame = 0; frame < 50; ++frame)
    {
        fixture.frame();
        CHECK(fixture.world().stats().pending == 0);
        for (int cell = 0; cell < 4; ++cell)
        {
            CAPTURE(cell);
            CHECK(drawers_of(fixture, cell) == 1);
        }
    }
    CHECK(drawn(fixture, "world:hlod:c2"));
    CHECK(drawn(fixture, "world:hlod:c3"));
}

TEST_CASE("world streaming: the coarser levels' nodes count against the HLOD limit with the cells' HLODs")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    assets::world_layout layout = two_level_row_layout(directory);
    // At -3 m the region needs three: cell 0's HLOD, cell 1's under the opened node over both, and the node over
    // cells 2 and 3.
    layout.streaming.max_loaded_hlods = 3;
    fixture.move_to(core::math::vec3{90.0f, 5.0f, 5.0f});
    fixture.world().load_world(std::move(layout));
    settle_quietly(fixture);
    for (const float x : {55.0f, 35.0f, -3.0f, 70.0f, -3.0f, 45.0f, 20.0f})
    {
        CAPTURE(x);
        fixture.move_to(core::math::vec3{x, 5.0f, 5.0f});
        for (int frame = 0; frame < 3; ++frame)
        {
            fixture.frame();
            CHECK(hlods_held(fixture) <= 3);
        }
        // Settled once nothing has been on its way in for a few frames in a row.
        for (int frame = 0, quiet = 0; frame < 2000 && quiet < 5; ++frame)
        {
            fixture.frame();
            CHECK(hlods_held(fixture) <= 3);
            quiet = fixture.world().stats().pending == 0 && hlods_read(fixture) ? quiet + 1 : 0;
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        check_coverage(fixture, x, true);
    }
    for (int x = 90; x >= -10; --x)
    {
        fixture.move_to(core::math::vec3{static_cast<float>(x), 5.0f, 5.0f});
        fixture.frame();
        CHECK(hlods_held(fixture) <= 3);
        check_coverage(fixture, static_cast<float>(x), false);
    }
}

TEST_CASE("world streaming: with several sources each region is drawn for the nearest, once")
{
    tests::temporary_directory directory;
    write_row(directory);
    streaming_fixture fixture;
    core::default_vfs().mount_directory(directory.path(), {}, false);
    fixture.move_to(core::math::vec3{-3.0f, 5.0f, 5.0f});
    fixture.world().load_world(two_level_row_layout(directory));
    const runtime::streaming_source_id other =
        fixture.world().add_source(core::math::dvec3{43.0, 5.0, 5.0}, {.radius = 1.0f});
    settle_quietly(fixture);
    fixture.frame();
    // Each end of the row near a source: every cell drawn once, the top node opened for both.
    for (int cell = 0; cell < 4; ++cell)
    {
        CAPTURE(cell);
        CHECK(drawers_of(fixture, cell) == 1);
    }
    CHECK_FALSE(drawn(fixture, "world:hlod2:2"));
    CHECK(drawn(fixture, "world:hlod:c0"));
    CHECK(drawn(fixture, "world:hlod:c3"));
    // The second source walks away: the far end goes back to its node, the near one stays as it is.
    for (int x = 43; x <= 120; ++x)
    {
        fixture.world().move_source(other, core::math::dvec3{static_cast<double>(x), 5.0, 5.0});
        fixture.frame();
        for (int cell = 0; cell < 4; ++cell)
        {
            CAPTURE(x);
            CAPTURE(cell);
            CHECK(drawers_of(fixture, cell) <= 1);
        }
    }
    settle_quietly(fixture);
    fixture.frame();
    check_coverage(fixture, -3.0f, true);
    CHECK(drawn(fixture, "world:hlod1:1"));
    CHECK(drawn(fixture, "world:hlod:c0"));
}

TEST_CASE("world streaming: a layout in memory with levels out of order or nodes of no level draws no such node")
{
    tests::temporary_directory directory;
    write_row(directory);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    {
        streaming_fixture fixture;
        core::default_vfs().mount_directory(directory.path(), {}, false);
        assets::world_layout layout = two_level_row_layout(directory);
        // The second level nearer than the first.
        layout.streaming.hlod_levels = {60.0f, 30.0f};
        fixture.move_to(core::math::vec3{50.0f, 5.0f, 5.0f});
        fixture.world().load_world(std::move(layout));
        settle_quietly(fixture);
        fixture.frame();
        CHECK(fixture.world().layout()->streaming.hlod_levels.empty());
        CHECK(fixture.world().layout()->hlod_nodes.empty());
        CHECK(fixture.world().stats().hlod_nodes == 0);
    }
    {
        streaming_fixture fixture;
        core::default_vfs().mount_directory(directory.path(), {}, false);
        assets::world_layout layout = two_level_row_layout(directory);
        // A node of a third level the world has not, and one of the first level that names no HLOD.
        layout.hlod_nodes.push_back(layout.hlod_nodes.back());
        layout.hlod_nodes.back().level = 3;
        layout.hlod_nodes.push_back(layout.hlod_nodes.front());
        layout.hlod_nodes.back().hlod.clear();
        // 40 m from the row, where the top node stands for it.
        fixture.move_to(core::math::vec3{80.0f, 5.0f, 5.0f});
        fixture.world().load_world(std::move(layout));
        settle_quietly(fixture);
        fixture.frame();
        CHECK(fixture.world().layout()->hlod_nodes.size() == 3);
        CHECK(drawn(fixture, "world:hlod2:2"));
        CHECK(fixture.engine.scenes->find(core::string_id{"world:hlod3:3"}) == nullptr);
    }
}
