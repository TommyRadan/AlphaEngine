// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <assets/irradiance_volume.hpp>
#include <assets/lightmap.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/lighting/baked_lighting.hpp>

namespace
{
    // A lightmap @p size texels across with its first @p levels levels.
    assets::lightmap lightmap_of(std::uint32_t size, std::size_t levels)
    {
        assets::lightmap lightmap;
        for (std::size_t level = 0; level < levels; ++level)
        {
            assets::half_float_level held;
            held.size = size;
            held.texels.assign(static_cast<std::size_t>(size) * size * 4, 0);
            lightmap.levels.push_back(std::move(held));
            size = size > 1 ? size / 2 : 1;
        }
        return lightmap;
    }
} // namespace

TEST_CASE("baked lighting: a lightmap's last level is its smallest, no further than its 1-texel level")
{
    CHECK(rendering_engine::lightmap_max_level(lightmap_of(32, 6)) == 5);
    CHECK(rendering_engine::lightmap_max_level(lightmap_of(32, 2)) == 1);
    CHECK(rendering_engine::lightmap_max_level(lightmap_of(32, 1)) == 0);
    CHECK(rendering_engine::lightmap_max_level(assets::lightmap{}) == 0);
}

TEST_CASE("baked lighting: a placement folds the proxy's scale and offset into the lightmap's corner of the page")
{
    const assets::lightmap lightmap = lightmap_of(256, 9);
    const rendering_engine::baked_lighting_placement placed =
        rendering_engine::place_lightmap(2, 1024, lightmap, core::math::vec4{0.5f, 0.5f, 0.25f, 0.0f}, 100, 40, false);
    CHECK(placed.page == 2);
    CHECK(placed.max_level == 8);
    CHECK(placed.fill == doctest::Approx(0.25f));
    CHECK(placed.scale_offset.x == doctest::Approx(0.125f));
    CHECK(placed.scale_offset.y == doctest::Approx(0.125f));
    CHECK(placed.scale_offset.z == doctest::Approx(0.0625f));
    CHECK(placed.scale_offset.w == doctest::Approx(0.0f));
    // A device whose vertex index leaves the base vertex out reads the run
    // from its start.
    CHECK(placed.uv_base == 100);
}

TEST_CASE("baked lighting: the uv base takes the base vertex out where the vertex index counts it")
{
    const assets::lightmap lightmap = lightmap_of(64, 7);
    const core::math::vec4 own{1.0f, 1.0f, 0.0f, 0.0f};
    // The geometry's fifth vertex, drawn from base vertex 40: its vertex
    // index is 45 where the base counts, 5 where it does not, and either way
    // its UV is the fifth of its run.
    for (const std::uint32_t run : {100u, 10u})
    {
        const rendering_engine::baked_lighting_placement counted =
            rendering_engine::place_lightmap(0, 64, lightmap, own, run, 40, true);
        CHECK(counted.uv_base + 45u == run + 5u);
        const rendering_engine::baked_lighting_placement uncounted =
            rendering_engine::place_lightmap(0, 64, lightmap, own, run, 40, false);
        CHECK(uncounted.uv_base + 5u == run + 5u);
    }
}

TEST_CASE("baked lighting: a sample stays inside the lightmap's square, inset by half a texel of its level")
{
    // A 32-texel lightmap on a 64-texel page fills half of it.
    const core::math::vec2 inside = rendering_engine::clamp_lightmap_uv(core::math::vec2{0.2f, 0.3f}, 0.0f, 0.5f, 64);
    CHECK(inside.x == doctest::Approx(0.2f));
    CHECK(inside.y == doctest::Approx(0.3f));
    const core::math::vec2 edge = rendering_engine::clamp_lightmap_uv(core::math::vec2{0.9f, -0.1f}, 0.0f, 0.5f, 64);
    CHECK(edge.x == doctest::Approx(0.5f - 0.5f / 64.0f));
    CHECK(edge.y == doctest::Approx(0.5f / 64.0f));
    // Between levels 2 and 3 the coarser level's half texel, 4 of the page's.
    const core::math::vec2 coarse = rendering_engine::clamp_lightmap_uv(core::math::vec2{0.9f, 0.0f}, 2.3f, 0.5f, 64);
    CHECK(coarse.x == doctest::Approx(0.5f - 4.0f / 64.0f));
    CHECK(coarse.y == doctest::Approx(4.0f / 64.0f));
    // A level whose texel is the whole lightmap keeps every sample at its centre.
    const core::math::vec2 single = rendering_engine::clamp_lightmap_uv(core::math::vec2{0.9f, 0.0f}, 5.0f, 0.5f, 64);
    CHECK(single.x == doctest::Approx(0.25f));
    CHECK(single.y == doctest::Approx(0.25f));
}

TEST_CASE("baked lighting: a lightmap keeps its page while named, and a freed page goes to the next one")
{
    const assets::lightmap a_map = lightmap_of(4, 3);
    const assets::lightmap b_map = lightmap_of(4, 3);
    const assets::lightmap c_map = lightmap_of(4, 3);
    const assets::lightmap* a = &a_map;
    const assets::lightmap* b = &b_map;
    const assets::lightmap* c = &c_map;
    rendering_engine::lightmap_page_table table{2};

    const std::vector<const assets::lightmap*> first{a, b};
    table.assign(first);
    CHECK(table.page_of(a) == 0u);
    CHECK(table.page_of(b) == 1u);
    CHECK(table.taken().size() == 2);
    CHECK(table.depth() == 2);

    const std::vector<const assets::lightmap*> second{b, c};
    table.assign(second);
    CHECK_FALSE(table.page_of(a).has_value());
    CHECK(table.page_of(b) == 1u);
    CHECK(table.page_of(c) == 0u);
    REQUIRE(table.taken().size() == 1);
    CHECK(table.taken()[0].first == c);

    const std::vector<const assets::lightmap*> third{c};
    table.assign(third);
    CHECK(table.depth() == 1);
    CHECK(table.taken().empty());

    const std::vector<const assets::lightmap*> crowded{a, b, c};
    table.assign(crowded);
    CHECK(table.refused() == 1);
    CHECK(table.depth() == 2);

    table.assign({});
    CHECK(table.depth() == 0);
}

TEST_CASE("baked lighting: a volume's record takes world points into its box, its scale left out")
{
    assets::irradiance_volume volume;
    volume.counts = {5, 3, 2};
    volume.size = core::math::vec3{4.0f, 1.0f, 2.0f};
    assets::half_float_level level;
    level.size = assets::irradiance_atlas_tiles_across(30) * assets::irradiance_probe_tile;
    level.texels.assign(static_cast<std::size_t>(level.size) * level.size * 4, 0);
    volume.atlas.levels.push_back(level);

    const core::math::mat4 world = core::math::translate(core::math::vec3{3.0f, 0.0f, 0.0f}) *
                                   core::math::rotate(1.5707964f, core::math::vec3{0.0f, 1.0f, 0.0f}) *
                                   core::math::scale(core::math::vec3{2.0f});
    const std::array<float, rendering_engine::irradiance_volume_record_floats> record =
        rendering_engine::pack_irradiance_volume(world, volume, 3);

    // Local +x is world -z after the quarter turn about y; a unit along it
    // from the centre stays a unit (no scale).
    const core::math::vec3 point{3.0f, 0.0f, -1.0f};
    const auto row = [&](std::size_t r)
    { return record[r * 4] * point.x + record[r * 4 + 1] * point.y + record[r * 4 + 2] * point.z + record[r * 4 + 3]; };
    CHECK(row(0) == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(row(1) == doctest::Approx(0.0f).scale(1.0f));
    CHECK(row(2) == doctest::Approx(0.0f).scale(1.0f));

    CHECK(std::bit_cast<std::uint32_t>(record[12]) == 5u);
    CHECK(std::bit_cast<std::uint32_t>(record[13]) == 3u);
    CHECK(std::bit_cast<std::uint32_t>(record[14]) == 2u);
    CHECK(std::bit_cast<std::uint32_t>(record[15]) == 3u);
    CHECK(std::bit_cast<std::uint32_t>(record[16]) == volume.tiles_across());
    CHECK(record[17] == 4.0f);
    CHECK(record[19] == 2.0f);
    // The smallest spacing is y's: 1 over 2 cells.
    CHECK(record[20] == doctest::Approx(0.1f));
}
