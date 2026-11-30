// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// The lifetime of a node across the scenes of one scene manager: which scene owns it, and when its memory goes back
// while more than one scene holds commands that name it. The scene manager drains its scenes in load order, so a
// command queued on a later scene runs after an earlier scene's destroy command for the same node.

namespace
{
    using event_log = std::vector<std::string>;

    // Logs the lifetime hooks the store dispatches.
    struct lifetime_component
    {
        std::string tag;
        event_log* log{nullptr};

        void on_destroy()
        {
            log->push_back("destroy:" + tag);
        }
    };

    // A scene manager over a world that owns no GPU resource, with one scene loaded on top of the persistent one.
    struct two_scenes
    {
        two_scenes()
        {
            scenes.init();
        }

        ~two_scenes()
        {
            scenes.quit();
        }

        two_scenes(const two_scenes&) = delete;
        two_scenes& operator=(const two_scenes&) = delete;

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::scene& first{scenes.persistent_scene()};
        runtime::scene& second{scenes.load(core::string_id{"second"}, runtime::load_mode::additive)};
    };

    // Queues on @p queue a command that reads @p target and logs what it read.
    void queue_read(runtime::scene& queue, runtime::node& target, event_log& log, const char* tag)
    {
        queue.defer([&target, &log, tag]
                    { log.push_back(std::string{tag} + (target.is_destroy_pending() ? ":pending" : ":live")); });
    }
} // namespace

TEST_CASE("scene lifetime: a node linked into another scene is destroyed with commands queued in both")
{
    two_scenes fixture;
    event_log log;

    // Created by the first scene, then linked into the second: its own commands go to the second scene's queue.
    runtime::node& target = fixture.first.create_node(core::string_id{"target"});
    target.add_component(lifetime_component{"target", &log});
    fixture.second.root.add(target);
    const runtime::node_handle handle = target.handle();
    REQUIRE(target.scene() == &fixture.second);

    queue_read(fixture.first, target, log, "first");
    fixture.second.destroy_node(target);
    queue_read(fixture.second, target, log, "second");
    fixture.second.defer_set_active(target, false);

    fixture.scenes.apply_deferred();

    CHECK(log == event_log{"first:pending", "destroy:target", "second:pending"});
    CHECK_FALSE(handle.is_valid());
    CHECK(fixture.first.node_count() == 0);
    CHECK(fixture.second.node_count() == 0);
}

TEST_CASE("scene lifetime: a node destroyed in an earlier scene stays allocated until every scene has drained")
{
    two_scenes fixture;
    event_log log;

    runtime::node& target = fixture.first.create_node(core::string_id{"target"});
    runtime::node& child = fixture.first.create_node(core::string_id{"child"}, &target);
    child.add_component(lifetime_component{"child", &log});
    const runtime::node_handle handle = target.handle();
    const runtime::node_handle child_handle = child.handle();

    // The first scene drains first and runs the destroy; the commands the second scene holds for the subtree run
    // after it.
    fixture.first.destroy_node(target);
    queue_read(fixture.second, target, log, "second");
    queue_read(fixture.second, child, log, "child");
    fixture.second.defer_set_active(child, false);

    fixture.scenes.apply_deferred();

    CHECK(log == event_log{"destroy:child", "second:pending", "child:pending"});
    CHECK_FALSE(handle.is_valid());
    CHECK_FALSE(child_handle.is_valid());
    CHECK(fixture.first.node_count() == 0);
}

TEST_CASE("scene lifetime: a command one scene queues for another's node during the drain runs before the free")
{
    two_scenes fixture;
    event_log log;

    runtime::node& target = fixture.first.create_node(core::string_id{"target"});
    const runtime::node_handle handle = target.handle();

    // The second scene's command asks the first scene, already drained, to destroy the node and then reads it
    // again; the drain goes round until every scene is quiet before any node is freed.
    fixture.second.defer(
        [&fixture, &target, &log]
        {
            fixture.first.destroy_node(target);
            queue_read(fixture.second, target, log, "second");
        });

    fixture.scenes.apply_deferred();

    CHECK(log == event_log{"second:pending"});
    CHECK_FALSE(handle.is_valid());
    CHECK(fixture.first.pending_command_count() == 0);
    CHECK(fixture.second.pending_command_count() == 0);
}

TEST_CASE("scene lifetime: reparenting a node into another scene moves its ownership with its subtree")
{
    two_scenes fixture;
    runtime::scene& third = fixture.scenes.load(core::string_id{"third"}, runtime::load_mode::additive);

    runtime::node& moved = fixture.second.create_node(core::string_id{"moved"});
    runtime::node& child = fixture.second.create_node(core::string_id{"child"}, &moved);
    runtime::node& stays = fixture.second.create_node(core::string_id{"stays"});
    REQUIRE(fixture.second.node_count() == 3);

    third.root.add(moved);

    CHECK(moved.owning_scene() == &third);
    CHECK(child.owning_scene() == &third);
    CHECK(stays.owning_scene() == &fixture.second);
    CHECK(fixture.second.node_count() == 1);
    CHECK(third.node_count() == 2);
    CHECK(third.find(core::string_id{"child"}) == &child);

    // The scene the nodes came from goes; the moved subtree lives on in its new scene.
    const runtime::node_handle moved_handle = moved.handle();
    const runtime::node_handle child_handle = child.handle();
    const runtime::node_handle stays_handle = stays.handle();
    CHECK(fixture.scenes.unload(fixture.second));
    CHECK_FALSE(stays_handle.is_valid());
    CHECK(moved_handle.is_valid());
    CHECK(child_handle.is_valid());
    CHECK(moved.parent() == &third.root);

    // And its new scene destroys and frees it.
    third.destroy_node(moved);
    fixture.scenes.apply_deferred();
    CHECK_FALSE(moved_handle.is_valid());
    CHECK_FALSE(child_handle.is_valid());
    CHECK(third.node_count() == 0);
}

TEST_CASE("scene lifetime: a node pending destruction in one scene and moved to another is freed once")
{
    two_scenes fixture;
    event_log log;

    runtime::node& target = fixture.first.create_node(core::string_id{"target"});
    target.add_component(lifetime_component{"target", &log});
    const runtime::node_handle handle = target.handle();

    fixture.first.destroy_node(target);
    fixture.second.root.add(target);
    CHECK(target.owning_scene() == &fixture.second);

    fixture.scenes.apply_deferred();

    CHECK(log == event_log{"destroy:target"});
    CHECK_FALSE(handle.is_valid());
    CHECK(fixture.first.node_count() == 0);
    CHECK(fixture.second.node_count() == 0);
    CHECK(fixture.second.root.children().empty());
}
