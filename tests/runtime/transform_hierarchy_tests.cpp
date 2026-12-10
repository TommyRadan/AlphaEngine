// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <core/string_id.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

// The transform hierarchy of a scene: world matrices composed and cached by the nodes, recomputed only when an input
// changed, and the parent / child structure and name index, where detaching a child and dropping a node from the
// name index cost O(1) and neither changes the order the rest keep.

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

        runtime::scene scene;
    };

    core::math::vec3 position_of(const runtime::node& target)
    {
        const core::math::mat4 world = target.world_matrix();
        return core::math::vec3{world.m[12], world.m[13], world.m[14]};
    }

    // Logs its node's name from on_update.
    struct update_logger
    {
        std::vector<std::string>* log{nullptr};

        void on_update(runtime::node& owner)
        {
            log->emplace_back(owner.name().c_str());
        }
    };

    // A component with no hook, visited only through each_visited.
    struct marker
    {
        int value{0};
    };

    std::vector<std::string> names_of(const std::vector<runtime::node*>& nodes)
    {
        std::vector<std::string> names;
        names.reserve(nodes.size());
        for (const runtime::node* each : nodes)
        {
            names.emplace_back(each->name().c_str());
        }
        return names;
    }
} // namespace

TEST_CASE("hierarchy: detaching children keeps the order of the rest, and new children go last")
{
    scene_fixture fixture;
    runtime::node& parent = fixture.node("parent");
    runtime::node& a = fixture.node("a", &parent);
    runtime::node& b = fixture.node("b", &parent);
    runtime::node& c = fixture.node("c", &parent);
    runtime::node& d = fixture.node("d", &parent);

    parent.remove(b);
    parent.remove(d);
    CHECK(b.parent() == nullptr);
    CHECK(d.parent() == nullptr);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"a", "c"});

    // Detaching a node twice, or from a node that is not its parent, changes nothing.
    parent.remove(b);
    a.remove(c);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"a", "c"});

    parent.add(d);
    parent.add(b);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"a", "c", "d", "b"});

    // Moving a child under a sibling takes it out of its old parent's list.
    c.add(a);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"c", "d", "b"});
    CHECK(names_of(c.children()) == std::vector<std::string>{"a"});
}

TEST_CASE("hierarchy: insert places a new or existing child at an index, and the walk follows the new order")
{
    scene_fixture fixture;
    std::vector<std::string> log;
    runtime::node& parent = fixture.node("parent");
    runtime::node& a = fixture.node("a", &parent);
    runtime::node& b = fixture.node("b", &parent);
    runtime::node& c = fixture.node("c", &parent);
    runtime::node& elsewhere = fixture.node("elsewhere");
    runtime::node& d = fixture.node("d", &elsewhere);
    for (runtime::node* each : {&a, &b, &c, &d})
    {
        each->add_component(update_logger{&log});
    }

    parent.insert(d, 1);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"a", "d", "b", "c"});
    CHECK(elsewhere.children().empty());
    CHECK(d.sibling_index() == 1);

    // Reordering among siblings: later, earlier, and past the end.
    parent.insert(a, 2);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"d", "b", "a", "c"});
    parent.insert(c, 0);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"c", "d", "b", "a"});
    parent.insert(c, 99);
    CHECK(names_of(parent.children()) == std::vector<std::string>{"d", "b", "a", "c"});
    for (std::size_t i = 0; i < parent.children().size(); ++i)
    {
        CHECK(parent.children()[i]->sibling_index() == i);
    }

    fixture.scene.update();
    CHECK(log == std::vector<std::string>{"d", "b", "a", "c"});

    CHECK(fixture.scene.root.sibling_index() == 0);
}

TEST_CASE("hierarchy: a node destroyed among many siblings leaves the rest in order")
{
    scene_fixture fixture;
    runtime::node& parent = fixture.node("parent");
    std::vector<runtime::node*> kids;
    for (int i = 0; i < 100; ++i)
    {
        kids.push_back(&fixture.node(std::to_string(i).c_str(), &parent));
    }

    // Every other child, then the rest again, with a fresh child between the two drains.
    for (std::size_t i = 0; i < kids.size(); i += 2)
    {
        fixture.scene.destroy_node(*kids[i]);
    }
    fixture.scene.apply_deferred();
    runtime::node& late = fixture.node("late", &parent);

    std::vector<std::string> expected;
    for (int i = 1; i < 100; i += 2)
    {
        expected.push_back(std::to_string(i));
    }
    expected.emplace_back("late");
    CHECK(names_of(parent.children()) == expected);

    for (std::size_t i = 1; i < kids.size(); i += 2)
    {
        fixture.scene.destroy_node(*kids[i]);
    }
    fixture.scene.apply_deferred();
    REQUIRE(parent.children().size() == 1);
    CHECK(parent.children().front() == &late);
    CHECK(fixture.scene.node_count() == 2);
}

TEST_CASE("hierarchy: destroying ten thousand same-named children of one parent empties the parent and the name")
{
    scene_fixture fixture;
    runtime::node& parent = fixture.node("parent");
    const core::string_id name{"twin"};
    constexpr int count = 10000;
    for (int i = 0; i < count; ++i)
    {
        fixture.scene.create_node(name, &parent);
    }
    REQUIRE(parent.children().size() == count);

    // The oldest goes first and the newest last, the order that made both the name index and the child list
    // shift on every removal.
    for (runtime::node* child : parent.children())
    {
        fixture.scene.destroy_node(*child);
    }
    fixture.scene.apply_deferred();

    CHECK(parent.children().empty());
    CHECK(fixture.scene.find(name) == nullptr);
    CHECK(fixture.scene.node_count() == 1);
}

TEST_CASE("hierarchy: find returns the node that has held a name longest, as nodes come and go")
{
    scene_fixture fixture;
    const core::string_id name{"shared"};
    runtime::node& first = fixture.scene.create_node(name);
    runtime::node& second = fixture.scene.create_node(name);
    runtime::node& third = fixture.scene.create_node(name);
    CHECK(fixture.scene.find(name) == &first);

    // Dropping one from the middle keeps the oldest.
    second.set_name(core::string_id{"other"});
    CHECK(fixture.scene.find(name) == &first);
    CHECK(fixture.scene.find(core::string_id{"other"}) == &second);

    // Dropping the oldest hands the name to the next oldest.
    fixture.scene.destroy_node(first);
    fixture.scene.apply_deferred();
    CHECK(fixture.scene.find(name) == &third);

    // A node that takes the name back joins as the newest.
    second.set_name(name);
    CHECK(fixture.scene.find(name) == &third);
    third.set_name(core::string_id{});
    CHECK(fixture.scene.find(name) == &second);

    // Renaming a node to its own name changes nothing; dropping the last holder empties the name.
    second.set_name(name);
    CHECK(fixture.scene.find(name) == &second);
    fixture.scene.destroy_node(second);
    fixture.scene.apply_deferred();
    CHECK(fixture.scene.find(name) == nullptr);
}

TEST_CASE("hierarchy: a world matrix composes the parent chain and follows every change to it")
{
    scene_fixture fixture;
    runtime::node& top = fixture.node("top");
    runtime::node& middle = fixture.node("middle", &top);
    runtime::node& leaf = fixture.node("leaf", &middle);
    top.transform.set_position(core::math::vec3{1.0f, 0.0f, 0.0f});
    middle.transform.set_position(core::math::vec3{0.0f, 2.0f, 0.0f});
    leaf.transform.set_position(core::math::vec3{0.0f, 0.0f, 3.0f});
    CHECK(position_of(leaf) == core::math::vec3{1.0f, 2.0f, 3.0f});

    // A move of an ancestor reaches the leaf without any pass in between.
    top.transform.set_position(core::math::vec3{10.0f, 0.0f, 0.0f});
    CHECK(position_of(leaf) == core::math::vec3{10.0f, 2.0f, 3.0f});
    top.transform.set_scale(core::math::vec3{2.0f, 2.0f, 2.0f});
    CHECK(position_of(leaf) == core::math::vec3{10.0f, 4.0f, 6.0f});

    // A reparent takes the new parent's frame; a detach returns to world space.
    runtime::node& other = fixture.node("other");
    other.transform.set_position(core::math::vec3{0.0f, 0.0f, -5.0f});
    other.add(leaf);
    CHECK(position_of(leaf) == core::math::vec3{0.0f, 0.0f, -2.0f});
    other.remove(leaf);
    CHECK(position_of(leaf) == core::math::vec3{0.0f, 0.0f, 3.0f});

    // A caller-owned node whose parent is destroyed is orphaned back to world space (a scene-owned one would go
    // with its parent).
    runtime::node orphan;
    orphan.transform.set_position(core::math::vec3{0.0f, 0.0f, 3.0f});
    middle.add(orphan);
    CHECK(position_of(orphan) == core::math::vec3{10.0f, 4.0f, 6.0f});
    fixture.scene.destroy_node(middle);
    fixture.scene.apply_deferred();
    CHECK(orphan.parent() == nullptr);
    CHECK(position_of(orphan) == core::math::vec3{0.0f, 0.0f, 3.0f});
}

TEST_CASE("hierarchy: a world matrix is recomputed only when its own pose, its parent or an ancestor changed")
{
    scene_fixture fixture;
    runtime::node& top = fixture.node("top");
    runtime::node& left = fixture.node("left", &top);
    runtime::node& right = fixture.node("right", &top);
    runtime::node& leaf = fixture.node("leaf", &left);

    const uint64_t top_version = top.world_version();
    const uint64_t left_version = left.world_version();
    const uint64_t right_version = right.world_version();
    const uint64_t leaf_version = leaf.world_version();
    CHECK(top_version != 0);
    CHECK(leaf.world_version() == leaf_version);
    fixture.scene.propagate_transforms();
    CHECK(leaf.world_version() == leaf_version);

    // A sibling's move, and a change to a node outside the scene, leave the others' matrices alone.
    right.transform.set_position(core::math::vec3{1.0f, 0.0f, 0.0f});
    runtime::node loose;
    loose.transform.set_position(core::math::vec3{2.0f, 0.0f, 0.0f});
    fixture.scene.propagate_transforms();
    CHECK(right.world_version() != right_version);
    CHECK(top.world_version() == top_version);
    CHECK(left.world_version() == left_version);
    CHECK(leaf.world_version() == leaf_version);

    // A move pushes down the subtree below the moved node only.
    const uint64_t right_moved = right.world_version();
    left.transform.set_position(core::math::vec3{0.0f, 1.0f, 0.0f});
    CHECK(leaf.world_version() != leaf_version);
    CHECK(left.world_version() != left_version);
    CHECK(top.world_version() == top_version);
    CHECK(right.world_version() == right_moved);

    // Each recompute takes a fresh stamp, never one another matrix holds.
    CHECK(left.world_version() != leaf.world_version());
    CHECK(right.world_version() != leaf.world_version());

    // Setting a pose to the value it already has still counts as a change.
    const uint64_t leaf_settled = leaf.world_version();
    leaf.transform.set_position(leaf.transform.get_position());
    CHECK(leaf.world_version() != leaf_settled);
}

TEST_CASE("hierarchy: propagation settles a deep chain, and reads after it agree with the chain")
{
    scene_fixture fixture;
    std::vector<runtime::node*> chain;
    runtime::node* link = nullptr;
    for (int i = 0; i < 2000; ++i)
    {
        link = &fixture.scene.create_node(core::string_id{"link"}, link);
        link->transform.set_position(core::math::vec3{1.0f, 0.0f, 0.0f});
        chain.push_back(link);
    }

    fixture.scene.propagate_transforms();
    CHECK(position_of(*chain.back()).x == doctest::Approx(2000.0f));

    // A move of the top reaches the whole chain through one pass, and no node is recomputed twice for it.
    chain.front()->transform.set_position(core::math::vec3{0.0f, 0.0f, 0.0f});
    fixture.scene.propagate_transforms();
    std::vector<uint64_t> versions;
    for (const runtime::node* each : chain)
    {
        versions.push_back(each->world_version());
    }
    for (std::size_t i = 0; i < chain.size(); ++i)
    {
        CHECK(position_of(*chain[i]).x == doctest::Approx(static_cast<float>(i)));
        CHECK(chain[i]->world_version() == versions[i]);
    }
    // Parents before children: every stamp in the chain is newer than its parent's.
    CHECK(std::is_sorted(versions.begin(), versions.end()));
}

TEST_CASE("hierarchy: a hook dispatch follows every change of structure made since the previous one")
{
    scene_fixture fixture;
    std::vector<std::string> log;
    runtime::node& a = fixture.node("a");
    runtime::node& b = fixture.node("b");
    runtime::node& b1 = fixture.node("b1", &b);
    for (runtime::node* each : {&a, &b, &b1})
    {
        each->add_component(update_logger{&log});
    }

    fixture.scene.update();
    CHECK(log == std::vector<std::string>{"a", "b", "b1"});

    // Nothing changed: the same nodes, in the same order.
    log.clear();
    fixture.scene.update();
    CHECK(log == std::vector<std::string>{"a", "b", "b1"});

    // A reparent moves the node in the order; a disabled subtree drops out, and comes back when enabled.
    log.clear();
    b1.add(a);
    fixture.scene.update();
    CHECK(log == std::vector<std::string>{"b", "b1", "a"});

    log.clear();
    b.set_active(false);
    fixture.scene.update();
    CHECK(log.empty());

    log.clear();
    b.set_active(true);
    runtime::node& c = fixture.node("c");
    c.add_component(update_logger{&log});
    fixture.scene.update();
    CHECK(log == std::vector<std::string>{"b", "b1", "a", "c"});

    // A node destroyed leaves the walk with its subtree.
    log.clear();
    fixture.scene.destroy_node(b1);
    fixture.scene.apply_deferred();
    fixture.scene.update();
    CHECK(log == std::vector<std::string>{"b", "c"});
}

TEST_CASE("hierarchy: each_visited follows the structure without any update or propagation in between")
{
    scene_fixture fixture;
    runtime::node& a = fixture.node("a");
    runtime::node& b = fixture.node("b");
    a.add_component(marker{1});
    b.add_component(marker{2});

    auto visited = [&fixture]
    {
        std::vector<int> values;
        fixture.scene.each_visited<marker>([&values](runtime::node&, marker& m) { values.push_back(m.value); });
        return values;
    };

    // The scene has no hooked type: its update and fixed step dispatch nothing, and the walk is taken on demand.
    fixture.scene.fixed_update();
    fixture.scene.update();
    CHECK(visited() == std::vector<int>{1, 2});

    b.add(a);
    CHECK(visited() == std::vector<int>{2, 1});

    b.set_active(false);
    CHECK(visited().empty());

    b.set_active(true);
    runtime::node& c = fixture.node("c");
    c.add_component(marker{3});
    CHECK(visited() == std::vector<int>{2, 1, 3});
}

TEST_CASE("hierarchy: a pass with nothing changed since the last one leaves every matrix as it was")
{
    scene_fixture fixture;
    runtime::node& top = fixture.node("top");
    runtime::node& leaf = fixture.node("leaf", &top);
    leaf.transform.set_position(core::math::vec3{0.0f, 1.0f, 0.0f});
    fixture.scene.propagate_transforms();
    const uint64_t settled = leaf.world_version();

    fixture.scene.propagate_transforms();
    fixture.scene.propagate_transforms();
    CHECK(leaf.world_version() == settled);

    // A disabled subtree is not walked, but its matrices still answer for its poses when read.
    top.set_active(false);
    top.transform.set_position(core::math::vec3{5.0f, 0.0f, 0.0f});
    fixture.scene.propagate_transforms();
    CHECK(position_of(leaf) == core::math::vec3{5.0f, 1.0f, 0.0f});
}

TEST_CASE("hierarchy: a node 100 km out under three parents keeps its world position to within 0.1 mm")
{
    scene_fixture fixture;
    runtime::node& region = fixture.node("region");
    runtime::node& district = fixture.node("district", &region);
    runtime::node& building = fixture.node("building", &district);
    runtime::node& crate = fixture.node("crate", &building);

    region.transform.set_position(core::math::dvec3{99000.0, 100000.0, 0.0});
    district.transform.set_position(core::math::dvec3{900.0, -0.5, 0.0});
    district.transform.set_rotation(core::math::vec3{0.0f, 0.0f, 0.0f});
    building.transform.set_position(core::math::dvec3{99.5, 0.25, 10.0});
    crate.transform.set_position(core::math::dvec3{0.4999, 0.2501, -9.0});
    fixture.scene.propagate_transforms();

    const core::math::dvec3 expected{99999.9999, 100000.0001, 1.0};
    const core::math::dvec3 world = crate.world_position();
    CHECK(std::abs(world.x - expected.x) < 1e-4);
    CHECK(std::abs(world.y - expected.y) < 1e-4);
    CHECK(std::abs(world.z - expected.z) < 1e-4);

    // Placing it back at the same world position solves for the same local one.
    crate.set_world_position(expected + core::math::dvec3{0.0001, 0.0, 0.0});
    fixture.scene.propagate_transforms();
    CHECK(std::abs(crate.world_position().x - 100000.0) < 1e-4);
}
