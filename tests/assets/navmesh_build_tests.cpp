// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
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

TEST_CASE("navmesh build: a volume's area changes the tiles it reaches alone, and flags that differ change every tile")
{
    const assets::navmesh::input_geometry plain = floor_of(10.0f);
    assets::navmesh::build_settings settings;
    settings.tile_size = 25;
    const assets::navmesh::tiling layout = assets::navmesh::plan_tiles(plain.bounds(), settings);
    const std::vector<std::uint64_t> before = assets::navmesh::tile_signatures(plain, settings, layout);

    // A volume over a corner of the floor, of area 5.
    assets::navmesh::input_geometry marked = plain;
    assets::navmesh::area_volume volume;
    volume.footprint = {math::vec3{-9.0f, -9.0f, 0.0f},
                        math::vec3{-7.0f, -9.0f, 0.0f},
                        math::vec3{-7.0f, -7.0f, 0.0f},
                        math::vec3{-9.0f, -7.0f, 0.0f}};
    volume.min_z = -1.0f;
    volume.max_z = 1.0f;
    volume.area = 5;
    marked.volumes.push_back(volume);
    const std::vector<std::uint64_t> after = assets::navmesh::tile_signatures(marked, settings, layout);
    REQUIRE(after.size() == before.size());
    std::size_t changed = 0;
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        changed += before[i] != after[i] ? 1 : 0;
    }
    CHECK(changed > 0);
    CHECK(changed < before.size());
    const std::vector<assets::navmesh::tile_coordinate> reached = assets::navmesh::tiles_touching(
        layout, core::math::aabb{math::vec3{-9.0f, -9.0f, -1.0f}, math::vec3{-7.0f, -7.0f, 1.0f}});
    REQUIRE_FALSE(reached.empty());
    const assets::navmesh::tile_coordinate corner = reached.front();
    CHECK(before[assets::navmesh::tile_index(layout, corner.x, corner.z)] !=
          after[assets::navmesh::tile_index(layout, corner.x, corner.z)]);
    // The tile under the volume is built differently: its polygons split by the area.
    CHECK(assets::navmesh::build_tile(plain, settings, layout, corner) !=
          assets::navmesh::build_tile(marked, settings, layout, corner));

    // The default flags add nothing; flags of their own change every tile.
    assets::navmesh::input_geometry flagged = plain;
    flagged.area_flags[5] = 0x02;
    const std::vector<std::uint64_t> reflagged = assets::navmesh::tile_signatures(flagged, settings, layout);
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        CHECK(before[i] != reflagged[i]);
    }

    // A link of the default area hashes as one before areas; one of another area does not.
    assets::navmesh::input_geometry linked = plain;
    linked.links.push_back(
        assets::navmesh::off_mesh_link{.start = math::vec3{0.0f, 0.0f, 0.0f}, .end = math::vec3{2.0f, 0.0f, 0.0f}});
    assets::navmesh::input_geometry jumped = linked;
    jumped.links.front().area = 7;
    CHECK(assets::navmesh::tile_signatures(linked, settings, layout) !=
          assets::navmesh::tile_signatures(jumped, settings, layout));
}
