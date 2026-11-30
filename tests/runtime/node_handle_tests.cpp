// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <core/math/math.hpp>
#include <core/time.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>
#include <runtime/scheduler.hpp>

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

    // One joint, and a clip holding it at @p offset.
    runtime::animator_component make_animator(const core::math::vec3& offset)
    {
        auto skeleton = std::make_shared<const runtime::animation::skeleton>(
            std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
        runtime::animation::joint_track track;
        track.joint = 0;
        track.translation.keys = {{.time = 0.0f, .value = offset}, {.time = 1.0f, .value = offset}};
        auto clip = std::make_shared<const runtime::animation::animation_clip>(
            "hold", std::vector<runtime::animation::joint_track>{track});
        return runtime::animator_component{std::move(skeleton), {std::move(clip)}};
    }

    // Starts the animator's clip again and writes its pose, as the animation systems do once per step and frame.
    void pose(runtime::animator_component& animator)
    {
        animator.play(0);
        animator.advance(1.0 / 64.0);
        animator.apply(1.0);
    }

    // A loaded model of one node with nothing to draw, so it instantiates without a GPU.
    std::shared_ptr<const rendering_engine::gltf_asset> make_loaded_model()
    {
        auto asset = std::make_shared<rendering_engine::gltf_asset>();
        asset->model.document.nodes.push_back(assets::gltf_node{.name = "spawned"});
        asset->model.document.root_nodes.push_back(0);
        asset->state = rendering_engine::gltf_asset::load_state::ready;
        return asset;
    }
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

TEST_CASE(
    "node_handle: an animator leaves a destroyed bound node alone, and does not drive the node that takes its slot")
{
    scene_fixture fixture;
    const core::math::vec3 offset{1.0f, 2.0f, 3.0f};
    runtime::animator_component animator = make_animator(offset);
    runtime::node& kept = fixture.node("kept");
    runtime::node& victim = fixture.node("victim");
    runtime::node* const address = &victim;
    animator.bind_node(0, kept);
    animator.bind_node(0, victim);

    pose(animator);
    CHECK(kept.transform.get_position() == offset);
    CHECK(victim.transform.get_position() == offset);

    fixture.destroy(victim);
    runtime::node& successor = fixture.node("successor");
    REQUIRE(&successor == address);
    kept.transform.set_position({});

    pose(animator);
    CHECK(kept.transform.get_position() == offset);
    CHECK(successor.transform.get_position() == core::math::vec3{});
}

TEST_CASE("node_handle: a pending glTF spawn whose parent was destroyed spawns nothing, even under the node that "
          "takes its slot")
{
    scene_fixture fixture;
    core::time clock{0.25, 8};
    runtime::scheduler systems{clock};
    runtime::node& parent = fixture.node("parent");
    runtime::node* const address = &parent;
    int spawns = 0;
    const runtime::system_registration pending = runtime::instantiate_gltf_when_ready(
        systems, make_loaded_model(), parent, [&spawns](const std::vector<runtime::node*>&) { ++spawns; });

    fixture.destroy(parent);
    runtime::node& successor = fixture.node("successor");
    REQUIRE(&successor == address);

    systems.run_frame();
    CHECK(spawns == 0);
    CHECK(successor.children().empty());
    CHECK(fixture.scene.find(core::string_id{"spawned"}) == nullptr);
}

TEST_CASE("node_handle: a pending glTF spawn whose parent lives spawns under it")
{
    scene_fixture fixture;
    core::time clock{0.25, 8};
    runtime::scheduler systems{clock};
    runtime::node& parent = fixture.node("parent");
    std::vector<runtime::node*> roots;
    const runtime::system_registration pending =
        runtime::instantiate_gltf_when_ready(systems,
                                             make_loaded_model(),
                                             parent,
                                             [&roots](const std::vector<runtime::node*>& spawned) { roots = spawned; });

    systems.run_frame();
    REQUIRE(roots.size() == 1);
    CHECK(roots.front()->parent() == &parent);
    CHECK(roots.front()->name() == core::string_id{"spawned"});
}
