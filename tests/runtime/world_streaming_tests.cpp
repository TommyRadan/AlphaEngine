// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include <assets/asset_database.hpp>
#include <assets/world_layout.hpp>
#include <core/math/vec3.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/world_streaming.hpp>
#include <tests/support/test_support.hpp>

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

        // One frame of streaming, as the scheduler runs it.
        void frame()
        {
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
    CHECK(fixture.state(0) == cell_state::loaded);
    CHECK(fixture.state(1) == cell_state::unloaded);
    CHECK(fixture.scene_loaded(0));
    CHECK_FALSE(fixture.scene_loaded(1));
    runtime::scene* cell = fixture.engine.scenes->find(core::string_id{"world:c0"});
    REQUIRE(cell != nullptr);
    CHECK(cell->source_path() == std::filesystem::path{cell_path(0)});

    // A wider radius reaches the next cell: 5 m to its box, 1 m inside the 6 m radius.
    fixture.move_to(core::math::vec3{5.0f, 5.0f, 5.0f}, 6.0f);
    fixture.settle();
    CHECK(fixture.state(1) == cell_state::loaded);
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
    CHECK(fixture.state(1) == cell_state::loaded);

    // Into cell 2: cell 1's box is 5 m away, 4 m past the radius, within the 8 m margin, so it stays.
    fixture.move_to(core::math::vec3{25.0f, 5.0f, 5.0f});
    fixture.settle();
    CHECK(fixture.state(2) == cell_state::loaded);
    CHECK(fixture.state(1) == cell_state::loaded);
    CHECK(fixture.world().cells()[1].gap == doctest::Approx(4.0f));

    // Into cell 3: cell 1 is 15 m away, past the margin, and unloads; cell 2 is within it.
    fixture.move_to(core::math::vec3{35.0f, 5.0f, 5.0f});
    fixture.settle();
    CHECK(fixture.state(1) == cell_state::unloaded);
    CHECK_FALSE(fixture.scene_loaded(1));
    CHECK(fixture.state(2) == cell_state::loaded);
    CHECK(fixture.state(3) == cell_state::loaded);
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
    CHECK(fixture.state(0) == cell_state::loaded);
    CHECK(fixture.state(1) == cell_state::loaded);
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

    // The first update starts the reads; wait for every parse, then count what each update instantiates.
    fixture.frame();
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
    CHECK(fixture.state(0) == cell_state::loaded);
    CHECK(fixture.state(1) == cell_state::failed);
    CHECK(fixture.state(2) == cell_state::failed);
    CHECK(fixture.state(3) == cell_state::loaded);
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
    CHECK(fixture.state(0) == cell_state::loaded);
    CHECK(fixture.state(1) == cell_state::loaded);
    CHECK(fixture.state(2) == cell_state::loaded);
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
    CHECK(fixture.state(0) == cell_state::loaded);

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
        for (int frame = 0; frame < 2000 && fixture.state(static_cast<std::size_t>(index)) != cell_state::loaded;
             ++frame)
        {
            fixture.frame();
            CHECK(fixture.world().stats().loaded + fixture.world().stats().pending <= 2);
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        CHECK(fixture.state(static_cast<std::size_t>(index)) == cell_state::loaded);
    }
    // The cell kept is the one next to the source, not the one farthest behind it.
    CHECK(fixture.state(2) == cell_state::loaded);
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
    CHECK(fixture.state(0) == cell_state::loaded);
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
    CHECK(fixture.state(0) == cell_state::loaded);
    CHECK(fixture.state(1) == cell_state::loaded);
    CHECK(fixture.world().stats().cells_unloaded == 0);
}
