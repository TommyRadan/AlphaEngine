// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/terrain/terrain_lod.hpp>
#include <rendering_engine/terrain/terrain_material.hpp>
#include <rendering_engine/terrain/terrain_renderer.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A heightmap of @p resolution² samples: a ramp rising along +X, so
    // every node of a tree over it has a height range of its own.
    assets::heightmap ramp(uint32_t resolution)
    {
        assets::heightmap heights;
        heights.resolution = resolution;
        heights.samples.resize(static_cast<std::size_t>(resolution) * resolution);
        for (uint32_t row = 0; row < resolution; ++row)
        {
            for (uint32_t column = 0; column < resolution; ++column)
            {
                heights.samples[static_cast<std::size_t>(row) * resolution + column] =
                    static_cast<uint16_t>(65535u * column / (resolution - 1u));
            }
        }
        return heights;
    }

    // The total area of @p tiles, and whether no two of them overlap.
    struct coverage
    {
        double area{0.0};
        bool disjoint{true};
    };

    coverage cover(const rendering_engine::terrain_quadtree& tree,
                   const std::vector<rendering_engine::terrain_tile_key>& tiles)
    {
        coverage result;
        for (std::size_t i = 0; i < tiles.size(); ++i)
        {
            const core::math::aabb a = tree.bounds(tiles[i]);
            result.area += static_cast<double>(a.max.x - a.min.x) * static_cast<double>(a.max.y - a.min.y);
            for (std::size_t j = i + 1; j < tiles.size(); ++j)
            {
                const core::math::aabb b = tree.bounds(tiles[j]);
                const bool overlap = a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y;
                result.disjoint = result.disjoint && !overlap;
            }
        }
        return result;
    }
} // namespace

TEST_CASE("terrain lod: the tree is as deep as its leaves need to draw one quad per heightmap cell")
{
    const assets::heightmap small = ramp(65);
    const assets::heightmap medium = ramp(129);
    const assets::heightmap large = ramp(1025);
    CHECK(rendering_engine::terrain_quadtree{assets::terrain_heightfield{&small, 100.0f, 10.0f}}.depth() == 0);
    CHECK(rendering_engine::terrain_quadtree{assets::terrain_heightfield{&medium, 100.0f, 10.0f}}.depth() == 1);
    const rendering_engine::terrain_quadtree tree{assets::terrain_heightfield{&large, 4096.0f, 300.0f}};
    CHECK(tree.depth() == 4);
    CHECK(tree.tile_extent(4) == doctest::Approx(256.0f));
    CHECK(rendering_engine::terrain_quadtree{}.empty());
    CHECK(rendering_engine::select_terrain_tiles(rendering_engine::terrain_quadtree{}, {}, 2.0f).tiles.empty());

    // The root spans every height; each child's range lies in its parent's.
    const auto [low, high] = tree.height_range({0, 0, 0});
    CHECK(low == doctest::Approx(0.0f));
    CHECK(high == doctest::Approx(300.0f));
    const auto [west_low, west_high] = tree.height_range({1, 0, 0});
    const auto [east_low, east_high] = tree.height_range({1, 1, 0});
    CHECK(west_low == doctest::Approx(0.0f));
    CHECK(west_high < east_high);
    CHECK(east_low > 0.0f);
    CHECK(east_high == doctest::Approx(300.0f));
    CHECK(tree.height_range({9, 0, 0}) == std::pair<float, float>{0.0f, 0.0f});

    // A tile's skirt reaches below the lowest neighbour it can meet, and is
    // left off the terrain's border.
    const assets::terrain_tile corner = tree.tile({2, 0, 0});
    CHECK(corner.extent == doctest::Approx(1024.0f));
    CHECK(corner.min_x == doctest::Approx(-2048.0f));
    CHECK(corner.skirt > 0.0f);
    CHECK((corner.skirt_edges & assets::terrain_edge::west) == 0);
    CHECK((corner.skirt_edges & assets::terrain_edge::south) == 0);
    CHECK((corner.skirt_edges & assets::terrain_edge::east) != 0);
    CHECK((corner.skirt_edges & assets::terrain_edge::north) != 0);
}

TEST_CASE("terrain lod: an edit takes the height ranges over its samples again, and covers the tiles over them")
{
    // 129² samples a metre apart: 2 × 2 leaves of 64 m, flat at the bottom.
    assets::heightmap heights;
    heights.resolution = 129;
    heights.samples.assign(129u * 129u, 0);
    const assets::terrain_heightfield field{&heights, 128.0f, 10.0f};
    rendering_engine::terrain_quadtree tree{field};
    REQUIRE(tree.depth() == 1);

    // Rows 10 to 12 lie 116 to 118 m from the -Y edge: the north-west leaf.
    const assets::terrain_rect raised{10, 10, 13, 13};
    for (uint32_t row = raised.min_y; row < raised.max_y; ++row)
    {
        for (uint32_t column = raised.min_x; column < raised.max_x; ++column)
        {
            heights.samples[static_cast<std::size_t>(row) * 129u + column] = 65535;
        }
    }
    CHECK(tree.height_range({1, 0, 1}).second == doctest::Approx(0.0f));
    tree.refresh(field, raised);
    CHECK(tree.height_range({1, 0, 1}).second == doctest::Approx(10.0f));
    CHECK(tree.height_range({0, 0, 0}).second == doctest::Approx(10.0f));
    CHECK(tree.height_range({1, 1, 0}).second == doctest::Approx(0.0f));
    CHECK(tree.height_range({1, 0, 0}).second == doctest::Approx(0.0f));

    CHECK(tree.covers({1, 0, 1}, raised, 129));
    CHECK(tree.covers({0, 0, 0}, raised, 129));
    CHECK_FALSE(tree.covers({1, 1, 1}, raised, 129));
    CHECK_FALSE(tree.covers({1, 0, 0}, raised, 129));
    // A sample on the border between two leaves is in both.
    const assets::terrain_rect border{64, 10, 65, 11};
    CHECK(tree.covers({1, 0, 1}, border, 129));
    CHECK(tree.covers({1, 1, 1}, border, 129));
    CHECK_FALSE(tree.covers({1, 1, 0}, border, 129));
    CHECK_FALSE(tree.covers({1, 0, 1}, assets::terrain_rect{}, 129));
}

TEST_CASE("terrain lod: the tiles cover the terrain once, finest under the viewer and coarsest far from it")
{
    const assets::heightmap heights = ramp(513);
    const assets::terrain_heightfield field{&heights, 1024.0f, 50.0f};
    const rendering_engine::terrain_quadtree tree{field};
    REQUIRE(tree.depth() == 3);

    // From far above, the root alone.
    const rendering_engine::terrain_selection far =
        rendering_engine::select_terrain_tiles(tree, core::math::vec3{0.0f, 0.0f, 100000.0f}, 1.0f);
    REQUIRE(far.tiles.size() == 1);
    CHECK(far.tiles[0] == rendering_engine::terrain_tile_key{0, 0, 0});
    CHECK(far.split.empty());

    // Standing in a corner: leaves there, larger tiles away from it.
    const core::math::vec3 viewer{-500.0f, -500.0f, field.height(-500.0f, -500.0f) + 2.0f};
    const rendering_engine::terrain_selection near = rendering_engine::select_terrain_tiles(tree, viewer, 1.0f);
    const coverage covered = cover(tree, near.tiles);
    CHECK(covered.area == doctest::Approx(1024.0 * 1024.0));
    CHECK(covered.disjoint);
    const auto under = std::find_if(near.tiles.begin(),
                                    near.tiles.end(),
                                    [&](const rendering_engine::terrain_tile_key& key)
                                    {
                                        const core::math::aabb box = tree.bounds(key);
                                        return viewer.x >= box.min.x && viewer.x <= box.max.x &&
                                               viewer.y >= box.min.y && viewer.y <= box.max.y;
                                    });
    REQUIRE(under != near.tiles.end());
    CHECK(under->level == tree.depth());
    const uint32_t coarsest = std::min_element(near.tiles.begin(),
                                               near.tiles.end(),
                                               [](const auto& a, const auto& b) { return a.level < b.level; })
                                  ->level;
    CHECK(coarsest < tree.depth());
    CHECK(std::is_sorted(near.split.begin(), near.split.end()));
}

TEST_CASE("terrain lod: a split node stays split until the viewer is a quarter further than its threshold")
{
    const assets::heightmap heights = ramp(129);
    const rendering_engine::terrain_quadtree tree{assets::terrain_heightfield{&heights, 100.0f, 0.0f}};
    REQUIRE(tree.depth() == 1);
    // The root's box is the terrain's square at height 0; it splits within
    // 2 x 100 m of it.
    const core::math::vec3 inside{0.0f, 0.0f, 190.0f};
    const core::math::vec3 beyond{0.0f, 0.0f, 220.0f};
    const core::math::vec3 far_beyond{0.0f, 0.0f, 260.0f};
    const rendering_engine::terrain_selection split = rendering_engine::select_terrain_tiles(tree, inside, 2.0f);
    CHECK(split.tiles.size() == 4);
    CHECK(rendering_engine::select_terrain_tiles(tree, beyond, 2.0f).tiles.size() == 1);
    CHECK(rendering_engine::select_terrain_tiles(tree, beyond, 2.0f, split.split).tiles.size() == 4);
    CHECK(rendering_engine::select_terrain_tiles(tree, far_beyond, 2.0f, split.split).tiles.size() == 1);
}

TEST_CASE("terrain lod: a 4 km terrain at a sample a metre draws in about a hundred tiles from anywhere on it")
{
    // 4097 samples a side over 4096 m: a sample a metre, 64 x 64 leaves.
    assets::heightmap heights;
    heights.resolution = 4097;
    heights.samples.assign(static_cast<std::size_t>(4097) * 4097, 0);
    const assets::terrain_heightfield field{&heights, 4096.0f, 400.0f};
    const rendering_engine::terrain_quadtree tree{field};
    REQUIRE(tree.depth() == 6);
    std::size_t most = 0;
    for (const float x : {-2040.0f, -1000.0f, 0.0f, 777.0f, 2040.0f})
    {
        for (const float y : {-2040.0f, 0.0f, 1500.0f})
        {
            const rendering_engine::terrain_selection selection =
                rendering_engine::select_terrain_tiles(tree, core::math::vec3{x, y, 2.0f}, 1.0f);
            const coverage covered = cover(tree, selection.tiles);
            CHECK(covered.area == doctest::Approx(4096.0 * 4096.0));
            most = std::max(most, selection.tiles.size());
        }
    }
    MESSAGE("most tiles from a viewer on the terrain: " << most);
    CHECK(most <= 150);
}

TEST_CASE("terrain material: the template registers on the first terrain and builds its pipelines and caster")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);

    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::terrain_material_template(rendering_engine::gpu::bind_group_layout{});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());
    CHECK(descriptor.textures.size() == 8);
    CHECK(descriptor.keywords == std::vector<std::string>{"VIRTUAL_ALBEDO"});

    CHECK(library.find_template("terrain") == nullptr);
    const std::shared_ptr<rendering_engine::material_template> tmpl =
        rendering_engine::terrain_material_template(library);
    REQUIRE(tmpl != nullptr);
    CHECK(rendering_engine::terrain_material_template(library) == tmpl);
    CHECK(tmpl->has_shadow_caster());

    {
        std::unique_ptr<rendering_engine::material> terrain = library.create_material("terrain");
        REQUIRE(terrain != nullptr);
        CHECK_FALSE(terrain->has_keyword("HAS_TANGENTS"));
        CHECK(terrain->required_vertex_format() == assets::vertex_format::position_uv_normal);
        CHECK(terrain->draws_in_depth_prepass());
        CHECK(terrain->pipeline().valid());
        // The environment's switch starts off, as no environment is bound.
        const std::optional<core::math::vec4> environment = terrain->parameter("environment");
        REQUIRE(environment.has_value());
        CHECK(environment->x == doctest::Approx(0.0f));
        CHECK(environment->y == doctest::Approx(1.0f));

        // With holes, cut out in the image and the shadows alike.
        CHECK(terrain->set_keyword("ALPHA_TEST", true));
        CHECK(terrain->is_alpha_tested());
        CHECK_FALSE(terrain->draws_in_depth_prepass());
        CHECK(terrain->pipeline().valid());
        CHECK(tmpl->shadow_caster_variant(terrain->variant_key().keywords).path == "materials/terrain.hlsl");
        CHECK(device.pipeline_errors().empty());
    }
    library.quit();
}

TEST_CASE("terrain renderer: its proxies follow the tiles the viewer picks")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);
    REQUIRE(rendering_engine::terrain_material_template(library) != nullptr);
    std::unique_ptr<rendering_engine::material> terrain = library.create_material("terrain");
    REQUIRE(terrain != nullptr);

    {
        rendering_engine::render_world world;
        assets::heightmap heights = ramp(257);
        rendering_engine::terrain_renderer renderer;
        renderer.set_heightfield(assets::terrain_heightfield{&heights, 512.0f, 20.0f});
        renderer.set_material(terrain.get());
        REQUIRE(renderer.quadtree().depth() == 2);

        const core::math::mat4 placed = core::math::translate(core::math::vec3{100.0f, 0.0f, -5.0f});
        rendering_engine::terrain_draw_settings settings{};
        settings.casts_shadow = false;
        renderer.update(world, device, placed, core::math::vec3{100.0f - 200.0f, -200.0f, 0.0f}, settings);
        const std::size_t near = renderer.tile_count();
        CHECK(near > 1);
        CHECK(world.meshes().size() == near);
        for (const rendering_engine::mesh_proxy& proxy : world.meshes())
        {
            CHECK(proxy.source.mat == terrain.get());
            CHECK_FALSE(proxy.source.casts_shadow);
            CHECK(proxy.world.data()[12] == doctest::Approx(100.0f));
        }

        // An edit in place builds again the tiles over the samples it changed, and those alone.
        std::vector<const rendering_engine::mesh_asset*> before;
        for (const rendering_engine::mesh_proxy& proxy : world.meshes())
        {
            before.push_back(proxy.source.mesh.get());
        }
        heights.samples[0] = 30000;
        heights.samples[1] = 30000;
        renderer.invalidate(assets::terrain_rect{0, 0, 2, 1});
        renderer.update(world, device, placed, core::math::vec3{100.0f - 200.0f, -200.0f, 0.0f}, settings);
        REQUIRE(renderer.tile_count() == near);
        std::size_t rebuilt = 0;
        for (std::size_t i = 0; i < world.meshes().size(); ++i)
        {
            rebuilt += world.meshes()[i].source.mesh.get() != before[i] ? 1u : 0u;
        }
        CHECK(rebuilt >= 1);
        CHECK(rebuilt < near);

        // From far away the root alone, and a hidden terrain keeps its tiles.
        renderer.update(world, device, placed, core::math::vec3{0.0f, 0.0f, 1.0e5f}, settings);
        CHECK(renderer.tile_count() == 1);
        CHECK(world.meshes().size() == 1);
        renderer.set_visible(world, false);
        CHECK_FALSE(world.meshes()[0].visible);

        renderer.release(world);
        CHECK(world.meshes().empty());
        // Without a material nothing is drawn.
        renderer.set_material(nullptr);
        renderer.update(world, device, placed, core::math::vec3{}, settings);
        CHECK(world.meshes().empty());
    }
    CHECK(device.pipeline_errors().empty());
    terrain.reset();
    library.quit();
}

TEST_CASE("terrain lod: a tile of a terrain cut into tiles hangs a skirt along the edges it shares, and no other")
{
    const assets::heightmap heights = ramp(65);
    assets::terrain_heightfield field{&heights, 64.0f, 8.0f};
    const rendering_engine::terrain_quadtree alone{field};
    REQUIRE(alone.depth() == 0u);
    CHECK(alone.tile(rendering_engine::terrain_tile_key{}).skirt_edges == 0u);

    field.joined_edges = assets::terrain_edge::east | assets::terrain_edge::north;
    const rendering_engine::terrain_quadtree joined{field};
    CHECK(joined.tile(rendering_engine::terrain_tile_key{}).skirt_edges ==
          (assets::terrain_edge::east | assets::terrain_edge::north));
}
