// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <core/math/math.hpp>
#include <core/math/quat.hpp>
#include <editor/command_stack.hpp>
#include <editor/scene_commands.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    // A registered component with a field of each kind the tests edit.
    struct command_part
    {
        float speed{1.0f};
        std::string label;
    };

    // Counts how often its node is enabled and disabled, and whether it was destroyed.
    struct activity_probe
    {
        int* enabled{nullptr};
        int* destroyed{nullptr};

        void on_active_changed(runtime::node&, bool active)
        {
            if (enabled != nullptr)
            {
                *enabled += active ? 1 : -1;
            }
        }

        void on_destroy()
        {
            if (destroyed != nullptr)
            {
                ++*destroyed;
            }
        }
    };

    // A project scene and the editor's own, with its inactive trash node, as the editor keeps them.
    struct editing_fixture
    {
        editing_fixture()
        {
            scenes.init();
            level = &scenes.load("level", runtime::load_mode::additive);
            runtime::scene& editor_scene = scenes.load("editor", runtime::load_mode::additive);
            trash = &editor_scene.create_node("trash");
            trash->set_active(false);
        }

        ~editing_fixture()
        {
            scenes.quit();
        }

        editing_fixture(const editing_fixture&) = delete;
        editing_fixture& operator=(const editing_fixture&) = delete;

        std::vector<std::string> names(const runtime::node& parent) const
        {
            std::vector<std::string> result;
            for (const runtime::node* child : parent.children())
            {
                result.emplace_back(child->name().view());
            }
            return result;
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::scene* level{nullptr};
        runtime::node* trash{nullptr};
        editor::command_stack history;
    };

    template<typename T>
    T value_as(const std::optional<runtime::field_value>& value)
    {
        REQUIRE(value.has_value());
        const T* typed = std::get_if<T>(&*value);
        REQUIRE(typed != nullptr);
        return *typed;
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_component<command_part>("test_command_part")
        .field("speed", &command_part::speed)
        .field("label", &command_part::label);
}

TEST_CASE("scene commands: a pose edit is undone and redone exactly")
{
    editing_fixture fixture;
    runtime::node& cube = fixture.level->create_node("cube");
    const core::math::trs before = editor::pose_of(cube);
    core::math::trs after;
    after.translation = core::math::vec3{1.0f, 2.0f, 3.0f};
    after.rotation = core::math::quat_from_euler(core::math::vec3{0.1f, 0.2f, 0.3f});
    after.scale = core::math::vec3{2.0f, 2.0f, 2.0f};

    // The gizmo moves the node, then records the drag as one command.
    editor::set_pose(cube, after);
    fixture.history.record(editor::make_pose_command(cube, before, after));
    CHECK(fixture.history.undo_label() == "Move cube");

    REQUIRE(fixture.history.undo());
    CHECK(cube.transform.get_position() == before.translation);
    CHECK(cube.transform.get_scale() == before.scale);
    REQUIRE(fixture.history.redo());
    CHECK(cube.transform.get_position() == after.translation);
    const core::math::quat rotation = cube.transform.get_quaternion();
    CHECK(rotation.x == after.rotation.x);
    CHECK(rotation.y == after.rotation.y);
    CHECK(rotation.z == after.rotation.z);
    CHECK(rotation.w == after.rotation.w);
    CHECK(cube.transform.get_scale() == after.scale);
}

TEST_CASE("scene commands: a registered field is edited through the type registry and undone")
{
    editing_fixture fixture;
    runtime::node& cube = fixture.level->create_node("cube");
    cube.add_component(command_part{.speed = 1.0f, .label = "wood"});
    const auto speed = editor::property_target::of_component(typeid(command_part), "speed");
    const auto label = editor::property_target::of_component(typeid(command_part), "label");
    CHECK(value_as<float>(editor::read_property(cube, speed)) == doctest::Approx(1.0f));

    CHECK(fixture.history.execute(
        editor::make_property_command(cube, speed, runtime::field_value{1.0f}, runtime::field_value{4.0f})));
    CHECK(fixture.history.execute(editor::make_property_command(
        cube, label, runtime::field_value{std::string{"wood"}}, runtime::field_value{std::string{"stone"}})));
    CHECK(cube.get_component<command_part>()->speed == doctest::Approx(4.0f));
    CHECK(cube.get_component<command_part>()->label == "stone");
    CHECK(fixture.history.undo_label() == "Edit cube.label");

    fixture.history.undo();
    fixture.history.undo();
    CHECK(cube.get_component<command_part>()->speed == doctest::Approx(1.0f));
    CHECK(cube.get_component<command_part>()->label == "wood");

    // A field that is not there cannot be written, so the edit is not recorded.
    const auto missing = editor::property_target::of_component(typeid(command_part), "weight");
    CHECK_FALSE(editor::read_property(cube, missing).has_value());
    CHECK_FALSE(fixture.history.execute(
        editor::make_property_command(cube, missing, runtime::field_value{0.0f}, runtime::field_value{1.0f})));
}

TEST_CASE("scene commands: renaming and disabling a node are undone")
{
    editing_fixture fixture;
    runtime::node& cube = fixture.level->create_node("cube");
    fixture.history.execute(editor::make_rename_command(cube, "cube", "crate"));
    fixture.history.execute(editor::make_active_command(cube, false));
    CHECK(cube.name() == core::string_id{"crate"});
    CHECK_FALSE(cube.is_active());

    fixture.history.undo();
    CHECK(cube.is_active());
    fixture.history.undo();
    CHECK(cube.name() == core::string_id{"cube"});
}

TEST_CASE("scene commands: a reparent and a reorder put the node back where it stood on undo")
{
    editing_fixture fixture;
    runtime::scene& level = *fixture.level;
    runtime::node& a = level.create_node("a");
    runtime::node& b = level.create_node("b");
    runtime::node& c = level.create_node("c");
    runtime::node& child = level.create_node("child", &a);

    // Reorder: c to the front.
    CHECK(fixture.history.execute(editor::make_move_command(c, level.root, 0)));
    CHECK(fixture.names(level.root) == std::vector<std::string>{"c", "a", "b"});

    // Reparent: a under b; its child goes with it.
    CHECK(fixture.history.execute(editor::make_move_command(a, b, 0)));
    CHECK(fixture.names(level.root) == std::vector<std::string>{"c", "b"});
    CHECK(a.parent() == &b);
    CHECK(child.parent() == &a);

    fixture.history.undo();
    CHECK(fixture.names(level.root) == std::vector<std::string>{"c", "a", "b"});
    fixture.history.undo();
    CHECK(fixture.names(level.root) == std::vector<std::string>{"a", "b", "c"});
    fixture.history.redo();
    fixture.history.redo();
    CHECK(fixture.names(level.root) == std::vector<std::string>{"c", "b"});

    // A node cannot move under its own descendant.
    CHECK_FALSE(fixture.history.execute(editor::make_move_command(b, a, 0)));
    CHECK(a.parent() == &b);
}

TEST_CASE("scene commands: a deleted node waits, components and all, in the trash until its command goes")
{
    editing_fixture fixture;
    runtime::scene& level = *fixture.level;
    int enabled = 0;
    int destroyed = 0;
    runtime::node& first = level.create_node("first");
    runtime::node& lamp = level.create_node("lamp");
    level.create_node("last");
    lamp.add_component(activity_probe{&enabled, &destroyed});
    const runtime::node_handle lamp_handle = lamp.handle();

    CHECK(fixture.history.execute(editor::make_delete_command(lamp, *fixture.trash)));
    CHECK(fixture.names(level.root) == std::vector<std::string>{"first", "last"});
    CHECK(editor::is_in_trash(lamp, *fixture.trash));
    CHECK(enabled == -1);
    CHECK_FALSE(lamp.is_effective_active());

    // Undo puts it back where it stood, with the very component it had.
    fixture.history.undo();
    CHECK(fixture.names(level.root) == std::vector<std::string>{"first", "lamp", "last"});
    CHECK(lamp.scene() == &level);
    CHECK(enabled == 0);
    CHECK(lamp.get_component<activity_probe>() != nullptr);

    fixture.history.redo();
    fixture.scenes.apply_deferred();
    CHECK(destroyed == 0);

    // A new edit drops the history that could bring it back; it is destroyed then.
    fixture.history.clear();
    fixture.scenes.apply_deferred();
    CHECK(destroyed == 1);
    CHECK(lamp_handle.get() == nullptr);
    CHECK(first.parent() == &level.root);
}

TEST_CASE("scene commands: undoing a create moves the node to the trash and redoing brings it back")
{
    editing_fixture fixture;
    runtime::scene& level = *fixture.level;
    runtime::node& parent = level.create_node("parent");
    runtime::node& created = level.create_node("created", &parent);
    fixture.history.record(editor::make_create_command(created, *fixture.trash));
    CHECK(fixture.history.undo_label() == "Create created");

    fixture.history.undo();
    CHECK(parent.children().empty());
    CHECK(editor::is_in_trash(created, *fixture.trash));
    fixture.history.redo();
    CHECK(created.parent() == &parent);
    CHECK_FALSE(editor::is_in_trash(created, *fixture.trash));

    // Undone and then dropped: destroyed with its command.
    fixture.history.undo();
    const runtime::node_handle handle = created.handle();
    fixture.history.clear();
    fixture.scenes.apply_deferred();
    CHECK(handle.get() == nullptr);
}
