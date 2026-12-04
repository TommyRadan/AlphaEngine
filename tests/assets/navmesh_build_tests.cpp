// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include <assets/navmesh_build.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace
{
    namespace math = core::math;

    // A flat square of @p half metres a side about the origin, facing up.
    assets::navmesh::input_geometry floor_of(float half)
    {
        assets::navmesh::input_geometry geometry;
        const math::vec3 a{-half, -half, 0.0f};
        const math::vec3 b{half, -half, 0.0f};
        const math::vec3 c{half, half, 0.0f};
        const math::vec3 d{-half, half, 0.0f};
        geometry.add_triangle(a, b, c);
        geometry.add_triangle(a, c, d);
        return geometry;
    }
} // namespace

TEST_CASE("navmesh build: Recast's coordinates are the engine's turned to +Y up, and back")
{
    const math::vec3 point{1.0f, 2.0f, 3.0f};
    const std::array<float, 3> recast = assets::navmesh::to_recast(point);
    CHECK(recast[0] == 1.0f);
    CHECK(recast[1] == 3.0f);
    CHECK(recast[2] == -2.0f);
    const math::vec3 back = assets::navmesh::from_recast(recast.data());
    CHECK(back.x == point.x);
    CHECK(back.y == point.y);
    CHECK(back.z == point.z);
}

TEST_CASE("navmesh build: the tiles cover the geometry with a tile to spare, and a box touches the tiles under it")
{
    const assets::navmesh::input_geometry geometry = floor_of(10.0f);
    assets::navmesh::build_settings settings;
    settings.tile_size = 25; // 5 metres at 0.2 m a cell
    const assets::navmesh::tiling layout = assets::navmesh::plan_tiles(geometry.bounds(), settings);
    CHECK(layout.tile_width == doctest::Approx(5.0f));
    // 20 metres and a tile either side.
    CHECK(layout.tiles_x == 6);
    CHECK(layout.tiles_z == 6);
    CHECK(layout.max_tiles >= layout.tiles_x * layout.tiles_z);

    const std::vector<assets::navmesh::tile_coordinate> all = assets::navmesh::tiles_touching(layout, layout.bounds);
    CHECK(all.size() == 36);
    const std::vector<assets::navmesh::tile_coordinate> one = assets::navmesh::tiles_touching(
        layout, math::aabb{math::vec3{-9.0f, 9.0f, 0.0f}, math::vec3{-8.0f, 9.5f, 1.0f}});
    REQUIRE(one.size() == 1);
    // The engine's -X, +Y corner is Recast's low X, low Z: column 1, row 1.
    CHECK(one.front() == assets::navmesh::tile_coordinate{1, 1});
}

TEST_CASE("navmesh build: a tile over walkable ground has data, and one over nothing has none")
{
    const assets::navmesh::input_geometry geometry = floor_of(10.0f);
    assets::navmesh::build_settings settings;
    settings.tile_size = 25;
    const assets::navmesh::tiling layout = assets::navmesh::plan_tiles(geometry.bounds(), settings);

    std::string error;
    const std::vector<std::byte> inside =
        assets::navmesh::build_tile(geometry, settings, layout, assets::navmesh::tile_coordinate{2, 2}, &error);
    CHECK(error.empty());
    CHECK_FALSE(inside.empty());
    // The margin tiles hold nothing walkable.
    CHECK(assets::navmesh::build_tile(geometry, settings, layout, assets::navmesh::tile_coordinate{0, 0}).empty());
    // Nor does a tile outside the layout, or empty geometry.
    CHECK(assets::navmesh::build_tile(geometry, settings, layout, assets::navmesh::tile_coordinate{99, 0}).empty());
    CHECK(assets::navmesh::build_tile({}, settings, layout, assets::navmesh::tile_coordinate{2, 2}).empty());
}

TEST_CASE("navmesh build: ground steeper than the agent climbs is not walkable")
{
    // A ramp at 60 degrees, steeper than the default 45.
    assets::navmesh::input_geometry geometry;
    const float rise = 10.0f * 1.7320508f;
    geometry.add_triangle(math::vec3{-5.0f, -5.0f, 0.0f}, math::vec3{5.0f, -5.0f, rise}, math::vec3{5.0f, 5.0f, rise});
    geometry.add_triangle(math::vec3{-5.0f, -5.0f, 0.0f}, math::vec3{5.0f, 5.0f, rise}, math::vec3{-5.0f, 5.0f, 0.0f});
    assets::navmesh::build_settings settings;
    settings.tile_size = 100;
    const assets::navmesh::tiling layout = assets::navmesh::plan_tiles(geometry.bounds(), settings);
    for (int z = 0; z < layout.tiles_z; ++z)
    {
        for (int x = 0; x < layout.tiles_x; ++x)
        {
            CHECK(assets::navmesh::build_tile(geometry, settings, layout, assets::navmesh::tile_coordinate{x, z})
                      .empty());
        }
    }
}
