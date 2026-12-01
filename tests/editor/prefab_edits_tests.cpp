// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <editor/command_stack.hpp>
#include <editor/prefab_edits.hpp>
#include <editor/scene_commands.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    struct prefab_edit_part
    {
        std::string label;
    };

    // A level with a lamp post (a post with a bulb under it) between two other nodes, and the editor's trash.
    struct prefab_fixture
    {
        prefab_fixture()
        {
            scenes.init();
            level = &scenes.load("level", runtime::load_mode::single);
            level->create_node("before");
            post = &level->create_node("post");
            post->transform.set_position(core::math::vec3{4.0f, 0.0f, 0.0f});
            post->add_component(prefab_edit_part{.label = "iron"});
            runtime::node& bulb = level->create_node("bulb", post);
            bulb.add_component(prefab_edit_part{.label = "warm"});
            level->create_node("after");
            runtime::scene& editor_scene = scenes.load("editor", runtime::load_mode::additive);
            trash = &editor_scene.create_node("trash");
            trash->set_active(false);
        }

        ~prefab_fixture()
        {
            scenes.quit();
        }

        prefab_fixture(const prefab_fixture&) = delete;
        prefab_fixture& operator=(const prefab_fixture&) = delete;

        std::vector<std::string> names() const
        {
            std::vector<std::string> result;
            for (const runtime::node* child : level->root.children())
            {
                result.emplace_back(child->name().view());
            }
            return result;
        }

        std::string label_of(runtime::node& node)
        {
            const auto* part = node.get_component<prefab_edit_part>();
            REQUIRE(part != nullptr);
            return part->label;
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::scene* level{nullptr};
        runtime::node* post{nullptr};
        runtime::node* trash{nullptr};
        editor::command_stack history;
    };

    runtime::node& only_child(runtime::node& parent)
    {
        REQUIRE(parent.children().size() == 1);
        return *parent.children().front();
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<prefab_edit_part>("test_prefab_edit_part").field("label", &prefab_edit_part::label);
}

TEST_CASE("prefab edits: a node becomes a prefab and an instance of it takes its place, undoably")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "post.prefab.json";
    prefab_fixture fixture;
    runtime::node* instance = nullptr;
    std::string error;

    std::unique_ptr<editor::command> made = editor::make_prefab(*fixture.post, path, *fixture.trash, instance, error);
    REQUIRE(made != nullptr);
    REQUIRE(instance != nullptr);
    CHECK(std::filesystem::exists(path));
    CHECK(fixture.names() == std::vector<std::string>{"before", "post", "after"});
    CHECK(fixture.level->root.children()[1] == instance);
    CHECK(editor::prefab_instance_root(only_child(*instance)) == instance);
    CHECK(editor::prefab_reference(*instance) == core::os::path_to_utf8(path));
    CHECK(instance->transform.get_position() == core::math::vec3{4.0f, 0.0f, 0.0f});
    CHECK(fixture.label_of(only_child(*instance)) == "warm");
    CHECK(editor::is_in_trash(*fixture.post, *fixture.trash));
    fixture.history.record(std::move(made));

    // Undo puts the original back where it stood; redo the instance.
    fixture.history.undo();
    CHECK(fixture.level->root.children()[1] == fixture.post);
    CHECK(editor::is_in_trash(*instance, *fixture.trash));
    fixture.history.redo();
    CHECK(fixture.level->root.children()[1] == instance);
    CHECK(editor::prefab_instance_root(*fixture.post) == nullptr);
}

TEST_CASE("prefab edits: applying an instance writes its overrides to the prefab, and undo writes it back")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "post.prefab.json";
    prefab_fixture fixture;
    runtime::node* instance = nullptr;
    std::string error;
    fixture.history.record(editor::make_prefab(*fixture.post, path, *fixture.trash, instance, error));
    REQUIRE(instance != nullptr);
    const std::string original = tests::read_file(path);

    // Override the bulb and move the instance: the move stays the instance's own.
    only_child(*instance).get_component<prefab_edit_part>()->label = "cold";
    instance->transform.set_position(core::math::vec3{9.0f, 0.0f, 0.0f});
    std::unique_ptr<editor::command> applied = editor::apply_prefab(*instance, *fixture.trash, error);
    REQUIRE(applied != nullptr);
    fixture.history.record(std::move(applied));
    fixture.scenes.apply_deferred();

    runtime::node* fresh = runtime::instantiate_prefab(core::os::path_to_utf8(path), fixture.level->root);
    REQUIRE(fresh != nullptr);
    CHECK(fixture.label_of(only_child(*fresh)) == "cold");
    CHECK(fresh->transform.get_position() == core::math::vec3{4.0f, 0.0f, 0.0f});
    CHECK(fresh->get_component<runtime::prefab_instance_component>() != nullptr);
    CHECK(only_child(*fresh).get_component<runtime::prefab_instance_component>() == nullptr);
    // The applied instance overrides nothing but where it stands.
    const std::string level = runtime::save_scene(*fixture.level).to_string();
    CHECK(level.find("cold") == std::string::npos);

    fixture.history.undo();
    CHECK(tests::read_file(path) == runtime::scene_document::parse(original)->to_string());
    CHECK(runtime::save_scene(*fixture.level).to_string().find("cold") != std::string::npos);

    // Only an instance root can be applied.
    CHECK(editor::apply_prefab(*fixture.level->root.children().front(), *fixture.trash, error) == nullptr);
    CHECK_FALSE(error.empty());
}

TEST_CASE("prefab edits: reverting an instance drops its overrides and keeps where it stands, undoably")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "post.prefab.json";
    prefab_fixture fixture;
    runtime::node* instance = nullptr;
    std::string error;
    fixture.history.record(editor::make_prefab(*fixture.post, path, *fixture.trash, instance, error));
    REQUIRE(instance != nullptr);
    only_child(*instance).get_component<prefab_edit_part>()->label = "cold";
    instance->transform.set_position(core::math::vec3{9.0f, 0.0f, 0.0f});

    runtime::node* reverted = nullptr;
    std::unique_ptr<editor::command> revert = editor::revert_prefab(*instance, *fixture.trash, reverted, error);
    REQUIRE(revert != nullptr);
    REQUIRE(reverted != nullptr);
    fixture.history.record(std::move(revert));
    CHECK(fixture.level->root.children()[1] == reverted);
    CHECK(fixture.label_of(only_child(*reverted)) == "warm");
    CHECK(reverted->transform.get_position() == core::math::vec3{9.0f, 0.0f, 0.0f});

    fixture.history.undo();
    CHECK(fixture.level->root.children()[1] == instance);
    CHECK(fixture.label_of(only_child(*instance)) == "cold");
}

TEST_CASE("prefab edits: a placed instance goes last under its parent and an undo takes it away")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "post.prefab.json";
    prefab_fixture fixture;
    REQUIRE(runtime::save_subtree(*fixture.post).write(path));
    runtime::node* placed = nullptr;
    std::string error;
    fixture.history.record(
        editor::place_prefab(core::os::path_to_utf8(path), fixture.level->root, *fixture.trash, placed, error));
    REQUIRE(placed != nullptr);
    CHECK(fixture.level->root.children().back() == placed);
    fixture.history.undo();
    CHECK(fixture.names() == std::vector<std::string>{"before", "post", "after"});

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(
        editor::place_prefab(
            (directory.path() / "missing.prefab.json").string(), fixture.level->root, *fixture.trash, placed, error) ==
        nullptr);
}
