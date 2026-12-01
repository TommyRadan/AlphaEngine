// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>

#include <core/math/vec3.hpp>
#include <editor/play_session.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace
{
    struct play_part
    {
        int score{0};
    };

    // Counts the updates of the node it is on.
    struct play_ticker
    {
        int* updates{nullptr};

        void on_update(runtime::node&)
        {
            if (updates != nullptr)
            {
                ++*updates;
            }
        }
    };

    // The persistent scene with a node built in code, a project scene from a file, and the editor's scene.
    struct play_fixture
    {
        play_fixture()
        {
            scenes.init();
            built = &scenes.persistent_scene().create_node("built in code");
            level = &scenes.load("level", runtime::load_mode::single);
            runtime::node& crate = level->create_node("crate");
            crate.transform.set_position(core::math::vec3{1.0f, 0.0f, 0.0f});
            crate.add_component(play_part{.score = 3});
            editor_scene = &scenes.load("editor", runtime::load_mode::additive);
        }

        ~play_fixture()
        {
            scenes.quit();
        }

        play_fixture(const play_fixture&) = delete;
        play_fixture& operator=(const play_fixture&) = delete;

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::node* built{nullptr};
        runtime::scene* level{nullptr};
        runtime::scene* editor_scene{nullptr};
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_component<play_part>("test_play_part").field("score", &play_part::score);
}

TEST_CASE("play session: the edited scene plays as a copy and comes back untouched on stop")
{
    play_fixture fixture;
    const std::string edited = runtime::save_scene(*fixture.level).to_string();
    editor::play_session session;

    REQUIRE(session.start(fixture.scenes, fixture.editor_scene));
    CHECK(session.playing());
    CHECK_FALSE(session.start(fixture.scenes, fixture.editor_scene));
    CHECK_FALSE(fixture.scenes.is_enabled(*fixture.level));
    runtime::scene* copy = session.copy_of(fixture.scenes, *fixture.level);
    REQUIRE(copy != nullptr);
    CHECK(session.is_copy(fixture.scenes, *copy));
    CHECK(fixture.scenes.name_of(*copy) == core::string_id{"level (playing)"});
    CHECK(&fixture.scenes.active_scene() == copy);
    // The editor's own scene neither plays nor is copied.
    CHECK(fixture.scenes.is_enabled(*fixture.editor_scene));
    CHECK(session.copy_of(fixture.scenes, *fixture.editor_scene) == nullptr);
    CHECK(runtime::save_scene(*copy).to_string() == edited);

    // Play moves, edits, adds and deletes things in the copy.
    runtime::node* crate = copy->find("crate");
    REQUIRE(crate != nullptr);
    crate->transform.set_position(core::math::vec3{9.0f, 9.0f, 9.0f});
    crate->get_component<play_part>()->score = 100;
    copy->create_node("spawned");
    fixture.scenes.apply_deferred();

    REQUIRE(session.stop(fixture.scenes));
    CHECK_FALSE(session.playing());
    CHECK_FALSE(session.stop(fixture.scenes));
    CHECK(fixture.scenes.find("level (playing)") == nullptr);
    CHECK(fixture.scenes.is_enabled(*fixture.level));
    CHECK(&fixture.scenes.active_scene() == fixture.level);
    CHECK(runtime::save_scene(*fixture.level).to_string() == edited);
}

TEST_CASE("play session: the persistent scene plays in place and gets its poses back on stop")
{
    play_fixture fixture;
    fixture.built->transform.set_position(core::math::vec3{0.0f, 2.0f, 0.0f});
    runtime::node& child = fixture.scenes.persistent_scene().create_node("child", fixture.built);
    editor::play_session session;
    REQUIRE(session.start(fixture.scenes, fixture.editor_scene));

    fixture.built->transform.set_position(core::math::vec3{0.0f, 50.0f, 0.0f});
    child.set_active(false);
    runtime::node& spawned = fixture.scenes.persistent_scene().create_node("spawned");
    fixture.scenes.persistent_scene().create_node("spawned child", &spawned);
    const runtime::node_handle spawned_handle = spawned.handle();

    REQUIRE(session.stop(fixture.scenes));
    fixture.scenes.apply_deferred();
    CHECK(fixture.built->transform.get_position() == core::math::vec3{0.0f, 2.0f, 0.0f});
    CHECK(child.is_active());
    CHECK(spawned_handle.get() == nullptr);
    CHECK(fixture.scenes.persistent_scene().root.children().size() == 1);
}

TEST_CASE("play session: only the copy updates while playing")
{
    play_fixture fixture;
    int edited_updates = 0;
    fixture.level->find("crate")->add_component(play_ticker{&edited_updates});
    editor::play_session session;
    REQUIRE(session.start(fixture.scenes, fixture.editor_scene));

    // The copy's ticker comes from the snapshot only if the type is registered; give it one of its own.
    int copy_updates = 0;
    session.copy_of(fixture.scenes, *fixture.level)->find("crate")->add_component(play_ticker{&copy_updates});
    fixture.scenes.update();
    CHECK(edited_updates == 0);
    CHECK(copy_updates == 1);

    session.stop(fixture.scenes);
    fixture.scenes.update();
    CHECK(edited_updates == 1);
}
