// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <vector>

#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>

// A node_handle names a slot of the process-wide node registry and the slot's generation; destroying the node
// bumps the generation, so the handle reads as empty even once the slot, or the node's address in its scene's
// pool, has been taken by a later node.

namespace
{
    struct scene_fixture
    {
        scene_fixture()
        {
            scene.init();
        }

        ~scene_fixture()
        {
            scene.quit();
        }

        scene_fixture(const scene_fixture&) = delete;
        scene_fixture& operator=(const scene_fixture&) = delete;

        runtime::node& node(const char* name, runtime::node* parent = nullptr)
        {
            return scene.create_node(core::string_id{name}, parent);
        }

        // Destroys @p target and applies the command, as the scheduler's drain does.
        void destroy(runtime::node& target)
        {
            scene.destroy_node(target);
            scene.apply_deferred();
        }

        runtime::scene scene;
    };

    // Records whether the node's own handle still resolved when its on_destroy hook ran.
    struct handle_probe_component
    {
        runtime::node_handle self;
        bool* resolved_in_destroy{nullptr};

        void on_attach(runtime::node& owner)
        {
            self = owner.handle();
        }

        void on_destroy()
        {
            *resolved_in_destroy = self.is_valid();
        }
    };
} // namespace

TEST_CASE("node_handle: a default handle refers to nothing")
{
    const runtime::node_handle empty;
    CHECK(empty.get() == nullptr);
    CHECK_FALSE(empty.is_valid());
    CHECK(empty == runtime::node_handle{});
}

TEST_CASE("node_handle: a handle resolves to its node while the node lives, and every call returns the same one")
{
    scene_fixture fixture;
    runtime::node& target = fixture.node("target");
    const runtime::node_handle handle = target.handle();
    CHECK(handle.get() == &target);
    CHECK(handle == target.handle());
    CHECK(handle != fixture.node("other").handle());
}

TEST_CASE("node_handle: a destroyed node's handle reads as empty, even when a later node reuses its slot and address")
{
    scene_fixture fixture;
    runtime::node& victim = fixture.node("victim");
    runtime::node* const address = &victim;
    const runtime::node_handle stale = victim.handle();
    const std::size_t live = runtime::node_registry::live_count();

    fixture.destroy(victim);
    CHECK(stale.get() == nullptr);
    CHECK(runtime::node_registry::live_count() == live - 1);

    // The scene's pool and the registry both recycle the freed slot first.
    runtime::node& successor = fixture.node("successor");
    REQUIRE(&successor == address);
    CHECK(successor.handle().slot == stale.slot);
    CHECK(successor.handle() != stale);
    CHECK(stale.get() == nullptr);
    CHECK(successor.handle().get() == &successor);
}

TEST_CASE("node_handle: a subtree's handles all read as empty once its root is destroyed")
{
    scene_fixture fixture;
    runtime::node& root = fixture.node("root");
    runtime::node& child = fixture.node("child", &root);
    runtime::node& grandchild = fixture.node("grandchild", &child);
    const std::vector<runtime::node_handle> handles{root.handle(), child.handle(), grandchild.handle()};

    fixture.destroy(root);
    for (const runtime::node_handle& handle : handles)
    {
        CHECK_FALSE(handle.is_valid());
    }
}

TEST_CASE("node_handle: a node pending destruction still resolves until the drain")
{
    scene_fixture fixture;
    runtime::node& target = fixture.node("target");
    const runtime::node_handle handle = target.handle();

    fixture.scene.destroy_node(target);
    CHECK(handle.get() == &target);
    fixture.scene.apply_deferred();
    CHECK(handle.get() == nullptr);
}

TEST_CASE("node_handle: a node's components still resolve its handle from on_destroy")
{
    scene_fixture fixture;
    bool resolved = false;
    runtime::node& target = fixture.node("target");
    target.add_component(handle_probe_component{{}, &resolved});

    fixture.destroy(target);
    CHECK(resolved);
}

TEST_CASE("node_handle: a node constructed directly takes a handle, and gives it back when it goes out of scope")
{
    runtime::node_handle handle;
    {
        runtime::node local;
        handle = local.handle();
        CHECK(handle.get() == &local);
    }
    CHECK_FALSE(handle.is_valid());
}

TEST_CASE("node_handle: an unloaded scene's nodes read as empty")
{
    runtime::node_handle handle;
    {
        scene_fixture fixture;
        handle = fixture.node("target").handle();
        CHECK(handle.is_valid());
    }
    CHECK_FALSE(handle.is_valid());
}
