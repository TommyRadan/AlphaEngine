// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <assets/nav_volume.hpp>
#include <assets/navmesh_build.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace
{
    namespace math = core::math;
    namespace nav_volume = assets::nav_volume;

    // The twelve triangles of the box between @p low and @p high.
    void add_box(assets::navmesh::input_geometry& geometry, const math::vec3& low, const math::vec3& high)
    {
        std::array<math::vec3, 8> corners{};
        for (unsigned i = 0; i < 8; ++i)
        {
            corners[i] = math::vec3{
                (i & 1U) != 0 ? high.x : low.x, (i & 2U) != 0 ? high.y : low.y, (i & 4U) != 0 ? high.z : low.z};
        }
        static constexpr std::array<std::array<unsigned, 4>, 6> faces = {
            {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
        for (const std::array<unsigned, 4>& face : faces)
        {
            geometry.add_triangle(corners[face[0]], corners[face[1]], corners[face[2]]);
            geometry.add_triangle(corners[face[0]], corners[face[2]], corners[face[3]]);
        }
    }

    // A wall across the middle of a 20 m cube of space, from its floor to 6 m up and across its whole width.
    assets::navmesh::input_geometry wall()
    {
        assets::navmesh::input_geometry geometry;
        add_box(geometry, math::vec3{-0.5f, -10.0f, 0.0f}, math::vec3{0.5f, 10.0f, 6.0f});
        return geometry;
    }

    const math::aabb k_space{math::vec3{-10.0f, -10.0f, 0.0f}, math::vec3{10.0f, 10.0f, 20.0f}};
} // namespace

TEST_CASE("nav volume: cells near the geometry are blocked and the space away from it free, in few large cells")
{
    const nav_volume::volume space = nav_volume::build(wall(), k_space, {.voxel_size = 0.5f, .agent_radius = 0.5f});
    REQUIRE_FALSE(space.empty());
    CHECK(space.size >= 20.0f);
    CHECK(space.depth == 6);
    CHECK_FALSE(space.is_free(math::vec3{0.0f, 0.0f, 3.0f}));
    // Within the agent's radius of the wall's face.
    CHECK_FALSE(space.is_free(math::vec3{0.8f, 0.0f, 3.0f}));
    CHECK(space.is_free(math::vec3{3.0f, 0.0f, 3.0f}));
    CHECK(space.is_free(math::vec3{0.0f, 0.0f, 12.0f}));
    CHECK_FALSE(space.leaf_at(math::vec3{0.0f, 0.0f, 50.0f}).has_value());
    // Far fewer leaves than the 64^3 voxels a grid would hold.
    CHECK(space.free_leaves() + space.blocked_leaves() < 64U * 64U * 64U / 8U);
    const std::optional<nav_volume::cell> high = space.leaf_at(math::vec3{-8.0f, -8.0f, 18.0f});
    REQUIRE(high.has_value());
    CHECK(high->size > 2.0f);
}

TEST_CASE("nav volume: a path goes over a wall it cannot pass, every leg in free space")
{
    const nav_volume::volume space = nav_volume::build(wall(), k_space, {.voxel_size = 0.5f, .agent_radius = 0.5f});
    const math::vec3 from{-5.0f, 0.0f, 2.0f};
    const math::vec3 to{5.0f, 0.0f, 2.0f};
    CHECK_FALSE(nav_volume::segment_clear(space, from, to));
    const std::vector<math::vec3> path = nav_volume::find_path(space, from, to);
    REQUIRE(path.size() >= 3);
    CHECK(path.front() == from);
    CHECK(path.back() == to);
    float highest = 0.0f;
    for (std::size_t i = 1; i < path.size(); ++i)
    {
        CHECK(nav_volume::segment_clear(space, path[i - 1], path[i]));
        highest = std::max(highest, path[i].z);
    }
    // Over the wall's top, at 6 m, by the agent's radius.
    CHECK(highest > 6.4f);

    // A point in the wall, or outside the space, has no path.
    CHECK(nav_volume::find_path(space, math::vec3{0.0f, 0.0f, 3.0f}, to).empty());
    CHECK(nav_volume::find_path(space, from, math::vec3{0.0f, 0.0f, 40.0f}).empty());
}

TEST_CASE("nav volume: a path goes around a pillar it could go over only higher than the space")
{
    assets::navmesh::input_geometry geometry;
    // A pillar from the floor to the top of the space, in the way.
    add_box(geometry, math::vec3{-1.0f, -1.0f, 0.0f}, math::vec3{1.0f, 1.0f, 20.0f});
    const nav_volume::volume space = nav_volume::build(geometry, k_space, {.voxel_size = 0.5f, .agent_radius = 0.4f});
    const std::vector<math::vec3> path =
        nav_volume::find_path(space, math::vec3{-6.0f, 0.0f, 5.0f}, math::vec3{6.0f, 0.0f, 5.0f});
    REQUIRE(path.size() >= 3);
    float widest = 0.0f;
    for (std::size_t i = 1; i < path.size(); ++i)
    {
        CHECK(nav_volume::segment_clear(space, path[i - 1], path[i]));
        widest = std::max(widest, std::fabs(path[i].y));
    }
    CHECK(widest > 1.3f);
}

TEST_CASE("nav volume: the signature follows the geometry in the space, not its order, and the file round-trips")
{
    const nav_volume::build_settings settings{.voxel_size = 0.5f, .agent_radius = 0.5f};
    assets::navmesh::input_geometry geometry = wall();
    const std::uint64_t signature = nav_volume::geometry_signature(geometry, k_space, settings);

    // The same triangles in another order.
    assets::navmesh::input_geometry reversed;
    for (std::size_t i = geometry.indices.size(); i >= 3; i -= 3)
    {
        reversed.add_triangle(geometry.vertices[geometry.indices[i - 3]],
                              geometry.vertices[geometry.indices[i - 2]],
                              geometry.vertices[geometry.indices[i - 1]]);
    }
    CHECK(nav_volume::geometry_signature(reversed, k_space, settings) == signature);

    // A box far outside the space changes nothing; one inside it does.
    assets::navmesh::input_geometry outside = geometry;
    add_box(outside, math::vec3{50.0f, 50.0f, 0.0f}, math::vec3{51.0f, 51.0f, 1.0f});
    CHECK(nav_volume::geometry_signature(outside, k_space, settings) == signature);
    assets::navmesh::input_geometry inside = geometry;
    add_box(inside, math::vec3{5.0f, 5.0f, 0.0f}, math::vec3{6.0f, 6.0f, 1.0f});
    CHECK(nav_volume::geometry_signature(inside, k_space, settings) != signature);
    CHECK(nav_volume::geometry_signature(geometry, k_space, {.voxel_size = 1.0f, .agent_radius = 0.5f}) != signature);

    nav_volume::volume space = nav_volume::build(geometry, k_space, settings);
    space.scene = "scenes/sky.scene.json";
    CHECK(space.signature == signature);
    const std::vector<std::byte> bytes = nav_volume::write_volume(space);
    std::string error;
    const std::optional<nav_volume::volume> read = nav_volume::read_volume(bytes, error);
    REQUIRE_MESSAGE(read.has_value(), error);
    CHECK(read->nodes == space.nodes);
    CHECK(read->scene == space.scene);
    CHECK(read->signature == space.signature);
    CHECK(nav_volume::write_volume(*read) == bytes);
    CHECK(nav_volume::write_volume(nav_volume::build(geometry, k_space, settings)) ==
          nav_volume::write_volume(nav_volume::build(reversed, k_space, settings)));

    // Cut short, or not a volume at all.
    CHECK_FALSE(nav_volume::read_volume(std::span{bytes}.first(bytes.size() - 3), error).has_value());
    CHECK_FALSE(nav_volume::read_volume(std::span{bytes}.subspan(1), error).has_value());
}
