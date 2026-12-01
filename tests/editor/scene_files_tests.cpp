// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

#include <core/math/vec3.hpp>
#include <editor/command_stack.hpp>
#include <editor/scene_commands.hpp>
#include <editor/scene_files.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    struct scene_file_part
    {
        float weight{1.0f};
        std::string tag;
    };

    // The scenes the editor sees: the persistent one, a project scene and the editor's own.
    struct editing_fixture
    {
        editing_fixture()
        {
            scenes.init();
            level = &scenes.load("level", runtime::load_mode::single);
            editor_scene = &scenes.load("editor", runtime::load_mode::additive);
            trash = &editor_scene->create_node("trash");
            trash->set_active(false);
        }

        ~editing_fixture()
        {
            scenes.quit();
        }

        editing_fixture(const editing_fixture&) = delete;
        editing_fixture& operator=(const editing_fixture&) = delete;

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::scene* level{nullptr};
        runtime::scene* editor_scene{nullptr};
        runtime::node* trash{nullptr};
    };

    runtime::node* first_named(runtime::scene& scene, const char* name)
    {
        return scene.find(core::string_id{name});
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<scene_file_part>("test_scene_file_part")
        .field("weight", &scene_file_part::weight)
        .field("tag", &scene_file_part::tag);
}

TEST_CASE("scene files: the project scenes are every loaded scene but the persistent one and the editor's")
{
    editing_fixture fixture;
    runtime::scene& extra = fixture.scenes.load("extra", runtime::load_mode::additive);
    const std::vector<runtime::scene*> scenes = editor::project_scenes(fixture.scenes, fixture.editor_scene);
    CHECK(scenes == std::vector<runtime::scene*>{fixture.level, &extra});
}

TEST_CASE("scene files: a scene saved and opened again reads back the same document")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "level.scene.json";
    editing_fixture fixture;
    runtime::node& crate = fixture.level->create_node("crate");
    crate.transform.set_position(core::math::vec3{1.0f, 2.0f, 3.0f});
    crate.add_component(scene_file_part{.weight = 4.0f, .tag = "wood"});
    runtime::node& lid = fixture.level->create_node("lid", &crate);
    lid.set_active(false);

    REQUIRE(editor::save_scene_as(*fixture.level, path));
    CHECK(fixture.level->source_path() == path);
    const std::string saved = runtime::save_scene(*fixture.level).to_string();
    CHECK(tests::read_file(path) == saved);

    runtime::scene* opened = editor::open_scene(fixture.scenes, path, fixture.editor_scene);
    REQUIRE(opened != nullptr);
    CHECK(&fixture.scenes.active_scene() == opened);
    CHECK(runtime::save_scene(*opened).to_string() == saved);
    // The editor's scene stays through the open; the scene it replaced does not.
    CHECK(fixture.scenes.find("editor") == fixture.editor_scene);
    CHECK(editor::project_scenes(fixture.scenes, fixture.editor_scene) == std::vector<runtime::scene*>{opened});
    runtime::node* reopened = first_named(*opened, "crate");
    REQUIRE(reopened != nullptr);
    REQUIRE(reopened->get_component<scene_file_part>() != nullptr);
    CHECK(reopened->get_component<scene_file_part>()->tag == "wood");
}

TEST_CASE("scene files: a move undone and redone, saved and reloaded, persists")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "level.scene.json";
    editing_fixture fixture;
    runtime::node& crate = fixture.level->create_node("crate");
    REQUIRE(editor::save_scene_as(*fixture.level, path));

    editor::command_stack history;
    const core::math::trs before = editor::pose_of(crate);
    core::math::trs after = before;
    after.translation = core::math::vec3{5.0f, 0.0f, 0.0f};
    editor::set_pose(crate, after);
    history.record(editor::make_pose_command(crate, before, after));
    history.mark_saved();
    history.undo();
    history.redo();
    CHECK_FALSE(history.is_dirty());

    const editor::save_report report = editor::save_project_scenes(fixture.scenes, fixture.editor_scene);
    CHECK(report.failed == 0);
    CHECK(report.saved == std::vector<std::filesystem::path>{path});

    runtime::scene* reloaded = editor::open_scene(fixture.scenes, path, fixture.editor_scene);
    REQUIRE(reloaded != nullptr);
    runtime::node* moved = first_named(*reloaded, "crate");
    REQUIRE(moved != nullptr);
    CHECK(moved->transform.get_position() == after.translation);
}

TEST_CASE("scene files: a new scene replaces the project scenes and saves under scenes/ by its name")
{
    editing_fixture fixture;
    fixture.level->create_node("crate");
    runtime::scene& created = editor::new_scene(fixture.scenes, "untitled", fixture.editor_scene);
    CHECK(&fixture.scenes.active_scene() == &created);
    CHECK(created.root.children().empty());
    CHECK(editor::project_scenes(fixture.scenes, fixture.editor_scene) == std::vector<runtime::scene*>{&created});
    CHECK(runtime::default_scene_path(created, "untitled") == std::filesystem::path{"scenes/untitled.scene.json"});
}

TEST_CASE("scene files: a file that cannot be read opens nothing and unloads nothing")
{
    tests::temporary_directory directory;
    editing_fixture fixture;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(editor::open_scene(fixture.scenes, directory.path() / "missing.scene.json", fixture.editor_scene) == nullptr);
    CHECK(fixture.scenes.find("level") == fixture.level);
}
