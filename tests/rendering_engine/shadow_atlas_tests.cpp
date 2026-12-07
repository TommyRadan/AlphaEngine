// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/passes/shadow_atlas.hpp>

using rendering_engine::shadow_atlas_allocator;
using rendering_engine::shadow_atlas_assignment;
using rendering_engine::shadow_atlas_grant;
using rendering_engine::shadow_atlas_request;
using rendering_engine::shadow_atlas_tile;

namespace
{
    bool overlap(const shadow_atlas_tile& a, const shadow_atlas_tile& b)
    {
        return a.x < b.x + b.size && b.x < a.x + a.size && a.y < b.y + b.size && b.y < a.y + a.size;
    }

    // Every tile of every valid grant, for overlap checks.
    std::vector<shadow_atlas_tile> tiles_of(const std::vector<shadow_atlas_grant>& grants)
    {
        std::vector<shadow_atlas_tile> tiles;
        for (const shadow_atlas_grant& grant : grants)
        {
            for (uint32_t i = 0; i < grant.tile_count && grant.valid(); ++i)
            {
                tiles.push_back(grant.tiles[i]);
            }
        }
        return tiles;
    }

    bool disjoint(const std::vector<shadow_atlas_tile>& tiles)
    {
        for (std::size_t i = 0; i < tiles.size(); ++i)
        {
            for (std::size_t j = i + 1; j < tiles.size(); ++j)
            {
                if (overlap(tiles[i], tiles[j]))
                {
                    return false;
                }
            }
        }
        return true;
    }
} // namespace

TEST_CASE("shadow atlas: tiles are handed out top-left first and fill the atlas exactly")
{
    shadow_atlas_allocator atlas;
    atlas.reset(1024, 64);

    shadow_atlas_tile first{};
    REQUIRE(atlas.allocate(512, first));
    CHECK(first == shadow_atlas_tile{0, 0, 512});

    // A request is rounded up to a power of two.
    shadow_atlas_tile second{};
    REQUIRE(atlas.allocate(300, second));
    CHECK(second == shadow_atlas_tile{512, 0, 512});

    std::vector<shadow_atlas_tile> tiles{first, second};
    for (int i = 0; i < 8; ++i)
    {
        shadow_atlas_tile tile{};
        REQUIRE(atlas.allocate(256, tile));
        tiles.push_back(tile);
    }
    CHECK(atlas.free_area() == 0);
    CHECK(disjoint(tiles));

    shadow_atlas_tile none{};
    CHECK_FALSE(atlas.allocate(64, none));
    CHECK(none.size == 0);
}

TEST_CASE("shadow atlas: released quadrants merge back into the whole atlas")
{
    shadow_atlas_allocator atlas;
    atlas.reset(1024, 128);

    std::vector<shadow_atlas_tile> tiles;
    for (int i = 0; i < 16; ++i)
    {
        shadow_atlas_tile tile{};
        REQUIRE(atlas.allocate(256, tile));
        tiles.push_back(tile);
    }
    shadow_atlas_tile whole{};
    CHECK_FALSE(atlas.allocate(1024, whole));

    for (const shadow_atlas_tile& tile : tiles)
    {
        atlas.release(tile);
    }
    CHECK(atlas.free_area() == 1024u * 1024u);
    REQUIRE(atlas.allocate(1024, whole));
    CHECK(whole == shadow_atlas_tile{0, 0, 1024});
}

TEST_CASE("shadow atlas: requests outside the atlas's sizes are clamped or refused")
{
    shadow_atlas_allocator atlas;
    atlas.reset(1000, 100); // rounded down: a 512 atlas of 64-texel tiles at least
    CHECK(atlas.atlas_size() == 512);
    CHECK(atlas.min_tile_size() == 64);

    shadow_atlas_tile tile{};
    CHECK_FALSE(atlas.allocate(1024, tile));
    REQUIRE(atlas.allocate(8, tile));
    CHECK(tile.size == 64);
}

TEST_CASE("shadow atlas: the tile edge halves with the light's rank")
{
    using rendering_engine::shadow_atlas_tile_size;
    CHECK(shadow_atlas_tile_size(2048, 0, 128) == 2048);
    CHECK(shadow_atlas_tile_size(2048, 1, 128) == 1024);
    CHECK(shadow_atlas_tile_size(2048, 2, 128) == 1024);
    CHECK(shadow_atlas_tile_size(2048, 3, 128) == 512);
    CHECK(shadow_atlas_tile_size(2048, 6, 128) == 512);
    CHECK(shadow_atlas_tile_size(2048, 7, 128) == 256);
    CHECK(shadow_atlas_tile_size(256, 100, 128) == 128);
}

TEST_CASE("shadow atlas assignment: a light keeps its tiles while it asks for the same")
{
    shadow_atlas_assignment assignment;
    assignment.configure(4096, 128);

    std::vector<shadow_atlas_request> requests{{1, 1, 2048}, {2, 6, 1024}, {3, 1, 1024}};
    std::vector<shadow_atlas_grant> first;
    assignment.assign(requests, first);
    REQUIRE(first.size() == 3);
    CHECK(first[0].valid());
    CHECK(first[0].tile_size == 2048);
    CHECK(first[1].tile_count == 6);
    CHECK(first[1].tile_size == 1024);
    CHECK(first[2].tile_size == 1024);
    CHECK(disjoint(tiles_of(first)));

    // The same lights in another order keep their tiles.
    std::vector<shadow_atlas_request> reordered{requests[2], requests[0], requests[1]};
    std::vector<shadow_atlas_grant> second;
    assignment.assign(reordered, second);
    CHECK(second[0].tiles == first[2].tiles);
    CHECK(second[1].tiles == first[0].tiles);
    CHECK(second[2].tiles == first[1].tiles);

    // A light that stops asking frees its tiles for a newcomer.
    std::vector<shadow_atlas_request> replaced{requests[0], requests[1], {4, 1, 1024}};
    std::vector<shadow_atlas_grant> third;
    assignment.assign(replaced, third);
    CHECK(third[0].tiles == first[0].tiles);
    CHECK(third[2].tiles[0] == first[2].tiles[0]);
}

TEST_CASE("shadow atlas assignment: a more important light takes the tiles of less important ones")
{
    shadow_atlas_assignment assignment;
    assignment.configure(1024, 64);

    // Four lights fill the atlas with quarter tiles.
    std::vector<shadow_atlas_request> requests{{1, 1, 512}, {2, 1, 512}, {3, 1, 512}, {4, 1, 512}};
    std::vector<shadow_atlas_grant> grants;
    assignment.assign(requests, grants);
    CHECK(assignment.allocator().free_area() == 0);

    // A newcomer ahead of them all gets a full quarter: the least important
    // light makes room and, with nothing left at any edge, casts no shadow.
    std::vector<shadow_atlas_request> busier{{5, 1, 512}, {1, 1, 512}, {2, 1, 512}, {3, 1, 512}, {4, 1, 512}};
    assignment.assign(busier, grants);
    REQUIRE(grants.size() == 5);
    CHECK(grants[0].tile_size == 512);
    CHECK(grants[1].tile_size == 512);
    CHECK(grants[2].tile_size == 512);
    CHECK(grants[3].tile_size == 512);
    CHECK_FALSE(grants[4].valid());
    CHECK(disjoint(tiles_of(grants)));
}

TEST_CASE("shadow atlas assignment: lights that do not fit at their edge get smaller tiles")
{
    shadow_atlas_assignment assignment;
    assignment.configure(1024, 64);

    // Three spot lights take three quarters; a point light's six faces at
    // 256 need a quarter and a half, so they get 128 in the last quarter.
    std::vector<shadow_atlas_request> requests{{1, 1, 512}, {3, 1, 512}, {4, 1, 512}, {2, 6, 256}};
    std::vector<shadow_atlas_grant> grants;
    assignment.assign(requests, grants);
    CHECK(grants[0].tile_size == 512);
    CHECK(grants[1].tile_size == 512);
    CHECK(grants[2].tile_size == 512);
    CHECK(grants[3].tile_size == 128);
    CHECK(grants[3].tile_count == 6);
    CHECK(disjoint(tiles_of(grants)));

    // Once two spot lights go, the point light moves up to the edge it asks for.
    std::vector<shadow_atlas_request> fewer{{1, 1, 512}, {2, 6, 256}};
    assignment.assign(fewer, grants);
    CHECK(grants[0].tile_size == 512);
    CHECK(grants[1].tile_size == 256);
    CHECK(disjoint(tiles_of(grants)));
    CHECK(assignment.allocator().free_area() == 1024u * 1024u - 512u * 512u - 6u * 256u * 256u);
}

TEST_CASE("shadow atlas assignment: a new atlas size frees every tile")
{
    shadow_atlas_assignment assignment;
    assignment.configure(1024, 64);
    std::vector<shadow_atlas_request> requests{{1, 1, 1024}};
    std::vector<shadow_atlas_grant> grants;
    assignment.assign(requests, grants);
    CHECK(grants[0].tile_size == 1024);

    assignment.configure(2048, 64);
    CHECK(assignment.allocator().free_area() == 2048u * 2048u);
    assignment.assign(requests, grants);
    CHECK(grants[0].tiles[0] == shadow_atlas_tile{0, 0, 1024});
}

TEST_CASE("shadow tile cache: a tile is kept while its view and casters stay the same")
{
    using rendering_engine::shadow_tile_cache;
    namespace math = core::math;

    shadow_tile_cache cache;
    const shadow_atlas_tile tile{0, 0, 512};
    const math::mat4 view =
        math::look_at(math::vec3{0.0f, 0.0f, 5.0f}, math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f});
    const std::array<uint64_t, 2> caster{7, 9};
    const uint64_t casters = rendering_engine::shadow_caster_signature(rendering_engine::shadow_signature_seed, caster);

    // Never drawn: rendered.
    CHECK_FALSE(cache.keep(tile, view, casters, false));
    cache.end_frame();
    // Drawn the frame before with the same view and casters: kept.
    CHECK(cache.keep(tile, view, casters, false));
    cache.end_frame();
    // A caster changed: rendered again, then kept.
    CHECK_FALSE(cache.keep(tile, view, casters, true));
    cache.end_frame();
    CHECK(cache.keep(tile, view, casters, false));
    cache.end_frame();

    // Another view (the light moved) or other casters: rendered.
    const math::mat4 moved =
        math::look_at(math::vec3{0.0f, 1.0f, 5.0f}, math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f});
    CHECK_FALSE(cache.keep(tile, moved, casters, false));
    cache.end_frame();
    CHECK_FALSE(cache.keep(tile, moved, rendering_engine::shadow_signature_seed, false));
    cache.end_frame();

    // A frame the tile is not shown forgets it, and so does invalidate.
    CHECK(cache.keep(tile, moved, rendering_engine::shadow_signature_seed, false));
    cache.end_frame();
    cache.end_frame();
    CHECK(cache.size() == 0);
    CHECK_FALSE(cache.keep(tile, moved, rendering_engine::shadow_signature_seed, false));
    cache.end_frame();
    cache.invalidate();
    CHECK_FALSE(cache.keep(tile, moved, rendering_engine::shadow_signature_seed, false));
}

TEST_CASE("shadow tile cache: the caster signature tells casters and their order apart")
{
    using rendering_engine::shadow_caster_signature;
    const uint64_t seed = rendering_engine::shadow_signature_seed;
    const std::array<uint64_t, 1> a{1};
    const std::array<uint64_t, 1> b{2};
    const uint64_t ab = shadow_caster_signature(shadow_caster_signature(seed, a), b);
    const uint64_t ba = shadow_caster_signature(shadow_caster_signature(seed, b), a);
    CHECK(ab != ba);
    CHECK(ab == shadow_caster_signature(shadow_caster_signature(seed, a), b));
    CHECK(shadow_caster_signature(seed, a) != seed);
}

TEST_CASE("shadow atlas: an area light's face pick finds the tile each of its faces renders")
{
    rendering_engine::light_proxy rect;
    rect.type = rendering_engine::light_type::rect;
    rect.direction = core::math::vec3{0.0f, 0.0f, -1.0f};
    rect.tangent = core::math::vec3{0.0f, 1.0f, 0.0f};
    const auto faces = rendering_engine::area_shadow_faces(rect);

    // One-sided: five tiles, faces 0, 2, 3, 4 and 5, and nothing behind it.
    const std::array<int, 6> one_sided{0, -1, 1, 2, 3, 4};
    for (std::size_t face = 0; face < faces.size(); ++face)
    {
        CAPTURE(face);
        CHECK(rendering_engine::area_shadow_tile(rect, faces[face].dir * 3.0f) == one_sided[face]);
    }
    CHECK(rendering_engine::area_shadow_tile(rect, core::math::vec3{0.2f, 0.1f, 2.0f}) == -1);
    // Its frame: forward straight down, so straight below is its first face.
    CHECK(rendering_engine::area_shadow_tile(rect, core::math::vec3{0.1f, -0.2f, -2.0f}) == 0);

    // Two-sided: all six, in order.
    rect.two_sided = true;
    for (std::size_t face = 0; face < faces.size(); ++face)
    {
        CAPTURE(face);
        CHECK(rendering_engine::area_shadow_tile(rect, faces[face].dir) == static_cast<int>(face));
    }

    // Each face's up lies across its look direction.
    for (const rendering_engine::shadow_cube_face& face : faces)
    {
        CHECK(core::math::dot(face.dir, face.up) == doctest::Approx(0.0f));
    }

    // A tube's faces are a point light's, on the world axes.
    rendering_engine::light_proxy tube;
    tube.type = rendering_engine::light_type::tube;
    tube.direction = core::math::vec3{1.0f, 0.0f, 0.0f};
    tube.tangent = core::math::vec3{0.0f, 1.0f, 0.0f};
    const auto tube_faces = rendering_engine::area_shadow_faces(tube);
    const auto point_faces = rendering_engine::point_shadow_faces();
    for (std::size_t face = 0; face < tube_faces.size(); ++face)
    {
        CHECK(tube_faces[face].dir == point_faces[face].dir);
        CHECK(rendering_engine::area_shadow_tile(tube, point_faces[face].dir) == static_cast<int>(face));
    }
}
