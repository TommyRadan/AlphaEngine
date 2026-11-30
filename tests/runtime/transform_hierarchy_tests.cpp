// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <vector>

#include <core/string_id.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

// The parent / child structure and the name index of a scene: detaching a child and dropping a node from the name
// index cost O(1), and neither changes the order the rest keep.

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
