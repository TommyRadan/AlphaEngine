// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <assets/lightmap_bake.hpp>
#include <core/math/half.hpp>
#include <core/math/math.hpp>

namespace
{
    namespace math = core::math;

    // A unit square in the z = 0 plane, its lightmap UVs filling [0, 1].
    struct square
    {
        std::vector<math::vec3> positions{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        std::vector<math::vec3> normals{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
        std::vector<math::vec2> uvs{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        std::vector<uint32_t> indices{0, 1, 2, 0, 2, 3};

        assets::lightmap_bake_mesh mesh() const
        {
            return assets::lightmap_bake_mesh{positions, normals, uvs, indices};
        }
    };
} // namespace

TEST_CASE("lightmap bake: charts are packed apart inside their lightmaps, and spill into a new one when full")
{
    assets::lightmap_layout_options options;
    options.resolution = 64;
    options.texels_per_unit = 4.0f;
    options.padding = 2;
    const std::vector<float> areas{25.0f, 4.0f, 100.0f, 1.0f, 49.0f};
    const assets::lightmap_layout layout = assets::pack_lightmap_charts(areas, options);
    REQUIRE(layout.charts.size() == areas.size());
    CHECK(layout.charts[2].size == 40);
    CHECK(layout.charts[0].size == 20);
    for (std::size_t a = 0; a < layout.charts.size(); ++a)
    {
        const assets::lightmap_chart& one = layout.charts[a];
        CHECK(one.x + one.size <= options.resolution);
        CHECK(one.y + one.size <= options.resolution);
        CHECK(one.scale_offset.x == doctest::Approx(static_cast<float>(one.size) / 64.0f));
        CHECK(one.scale_offset.z == doctest::Approx(static_cast<float>(one.x) / 64.0f));
        for (std::size_t b = a + 1; b < layout.charts.size(); ++b)
        {
            const assets::lightmap_chart& other = layout.charts[b];
            if (one.lightmap != other.lightmap)
            {
                continue;
            }
            const bool apart =
                one.x + one.size + options.padding <= other.x || other.x + other.size + options.padding <= one.x ||
                one.y + one.size + options.padding <= other.y || other.y + other.size + options.padding <= one.y;
            CHECK(apart);
        }
    }

    const std::vector<float> many(12, 100.0f);
    const assets::lightmap_layout full = assets::pack_lightmap_charts(many, options);
    CHECK(full.lightmap_count > 1);
}

TEST_CASE("lightmap bake: a square's texels lie on its surface, each covered once")
{
    const square quad;
    const std::vector<assets::lightmap_bake_mesh> meshes{quad.mesh()};
    assets::lightmap_layout layout;
    layout.lightmap_count = 1;
    assets::lightmap_chart chart;
    chart.size = 8;
    chart.scale_offset = math::vec4{0.5f, 0.5f, 0.25f, 0.25f};
    layout.charts.push_back(chart);
    const std::vector<assets::lightmap_texel> texels = assets::rasterize_lightmap_texels(meshes, layout, 16);
    CHECK(texels.size() == 64);
    for (const assets::lightmap_texel& texel : texels)
    {
        CHECK(texel.x >= 4);
        CHECK(texel.x < 12);
        CHECK(texel.y >= 4);
        CHECK(texel.y < 12);
        CHECK(texel.position.x == doctest::Approx((static_cast<float>(texel.x) + 0.5f - 4.0f) / 8.0f));
        CHECK(texel.position.y == doctest::Approx((static_cast<float>(texel.y) + 0.5f - 4.0f) / 8.0f));
        CHECK(texel.position.z == doctest::Approx(0.0f));
        CHECK(texel.normal.z == doctest::Approx(1.0f));
    }
}

TEST_CASE("lightmap bake: a finished lightmap keeps even light, grows it into the padding and halves its levels")
{
    const square quad;
    const std::vector<assets::lightmap_bake_mesh> meshes{quad.mesh()};
    assets::lightmap_layout layout;
    layout.lightmap_count = 1;
    assets::lightmap_chart chart;
    chart.size = 8;
    chart.scale_offset = math::vec4{0.5f, 0.5f, 0.25f, 0.25f};
    layout.charts.push_back(chart);
    const std::vector<assets::lightmap_texel> texels = assets::rasterize_lightmap_texels(meshes, layout, 16);
    const std::vector<math::vec3> light(texels.size(), math::vec3{0.5f, 0.25f, 1.0f});

    assets::lightmap_finish_options options;
    options.dilation = 2;
    const assets::lightmap lightmap = assets::finish_lightmap(16, texels, light, options);
    REQUIRE(lightmap.levels.size() == 5);
    CHECK(lightmap.levels[4].size == 1);
    const auto texel = [&](uint32_t level, uint32_t x, uint32_t y, int channel)
    {
        const assets::half_float_level& held = lightmap.levels[level];
        return math::half_to_float(held.texels[(static_cast<std::size_t>(y) * held.size + x) * 4 + channel]);
    };
    // Inside the chart: the light, covered.
    CHECK(texel(0, 6, 6, 0) == doctest::Approx(0.5f));
    CHECK(texel(0, 6, 6, 2) == doctest::Approx(1.0f));
    CHECK(texel(0, 6, 6, 3) == 1.0f);
    // Just outside: grown into, not covered.
    CHECK(texel(0, 3, 6, 1) == doctest::Approx(0.25f));
    CHECK(texel(0, 3, 6, 3) == 0.0f);
    // Far outside: past the two rings of growth.
    CHECK(texel(0, 0, 15, 0) == 0.0f);
    // A level below keeps the light where the chart is.
    CHECK(texel(1, 3, 3, 0) == doctest::Approx(0.5f));

    const assets::lightmap again = assets::finish_lightmap(16, texels, light, options);
    for (std::size_t level = 0; level < lightmap.levels.size(); ++level)
    {
        CHECK(again.levels[level].texels == lightmap.levels[level].texels);
    }
    std::string error;
    CHECK(assets::valid_half_float_texture(lightmap, error));
}

TEST_CASE("lightmap bake: a chart is never smaller than its mesh's unwrap, and too large a one shrinks to fit")
{
    assets::lightmap_layout_options options;
    options.resolution = 64;
    options.texels_per_unit = 4.0f;
    options.padding = 2;
    // A tiny prop unwrapped for 32 texels takes 32, though its area asks for
    // 8 (the floor); one with no unwrap size takes the floor.
    const std::vector<float> areas{0.01f, 0.01f, 1.0e6f};
    const std::vector<uint32_t> unwrap{32, 0, 16};
    const assets::lightmap_layout layout = assets::pack_lightmap_charts(areas, options, unwrap);
    REQUIRE(layout.charts.size() == 3);
    CHECK(layout.charts[0].size == 32);
    CHECK(layout.charts[1].size == options.min_chart);
    // The huge one is cut to the lightmap less its padding.
    CHECK(layout.charts[2].size == 60);
    // A non-finite area sizes nothing past the floor.
    const std::vector<float> broken{std::numeric_limits<float>::quiet_NaN()};
    CHECK(assets::pack_lightmap_charts(broken, options).charts[0].size == options.min_chart);
}

TEST_CASE("lightmap bake: a triangle smaller than a texel, or with UVs that are not finite, covers nothing")
{
    std::vector<math::vec3> positions{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    std::vector<math::vec3> normals{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    // Between texel centres: from 0.1 to 0.3 of a 4-texel lightmap's first texel.
    std::vector<math::vec2> tiny{{0.01f, 0.01f}, {0.05f, 0.01f}, {0.01f, 0.05f}};
    std::vector<uint32_t> indices{0, 1, 2};
    assets::lightmap_layout layout;
    layout.lightmap_count = 1;
    layout.charts.push_back(assets::lightmap_chart{0, 0, 0, 4, math::vec4{1.0f, 1.0f, 0.0f, 0.0f}});
    std::vector<assets::lightmap_bake_mesh> meshes{assets::lightmap_bake_mesh{positions, normals, tiny, indices}};
    CHECK(assets::rasterize_lightmap_texels(meshes, layout, 4).empty());

    std::vector<math::vec2> broken{{0.0f, 0.0f}, {std::numeric_limits<float>::quiet_NaN(), 0.0f}, {0.0f, 1.0f}};
    meshes = {assets::lightmap_bake_mesh{positions, normals, broken, indices}};
    CHECK(assets::rasterize_lightmap_texels(meshes, layout, 4).empty());
}
