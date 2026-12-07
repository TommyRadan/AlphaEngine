// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <assets/mesh_data.hpp>
#include <assets/vertex.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/water/water_material.hpp>
#include <rendering_engine/water/water_mesh.hpp>
#include <rendering_engine/water/water_renderer.hpp>
#include <rendering_engine/water/water_waves.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    // Three waves of different ways, lengths and steepness, sharp enough
    // together that their crests are kept to the bound.
    rendering_engine::water_wave_set choppy()
    {
        rendering_engine::water_wave_set waves{};
        waves[0] = {20.0f, 12.0f, 0.6f, 1.0f};
        waves[1] = {-35.0f, 7.0f, 0.35f, 0.9f};
        waves[2] = {110.0f, 4.0f, 0.15f, 0.8f};
        return waves;
    }

    std::size_t vertex_count(const assets::mesh_data& mesh)
    {
        return mesh.vertex_stride != 0 ? mesh.vertex_bytes.size() / mesh.vertex_stride : 0u;
    }

    const assets::vertex_position_uv_normal& vertex_at(const assets::mesh_data& mesh, std::size_t index)
    {
        return reinterpret_cast<const assets::vertex_position_uv_normal*>(mesh.vertex_bytes.data())[index];
    }
} // namespace

TEST_CASE("water waves: still water is flat and level")
{
    const rendering_engine::water_wave_set still{};
    const rendering_engine::water_displacement moved =
        rendering_engine::water_displace(still, math::vec2{3.0f, -7.0f}, 12.0f);
    CHECK(moved.offset.x == doctest::Approx(0.0f));
    CHECK(moved.offset.y == doctest::Approx(0.0f));
    CHECK(moved.offset.z == doctest::Approx(0.0f));
    CHECK(moved.normal.z == doctest::Approx(1.0f));
    const rendering_engine::water_surface_sample sample =
        rendering_engine::water_surface_at(still, math::vec2{3.0f, -7.0f}, 12.0f);
    CHECK(sample.height == doctest::Approx(0.0f));
    CHECK(sample.normal.z == doctest::Approx(1.0f));
    const math::vec2 reach = rendering_engine::water_wave_reach(still);
    CHECK(reach.x == doctest::Approx(0.0f));
    CHECK(reach.y == doctest::Approx(0.0f));
}

TEST_CASE("water waves: a wave without steepness is a sine travelling at the speed of deep water")
{
    rendering_engine::water_wave_set waves{};
    waves[0] = {90.0f, 16.0f, 0.5f, 0.0f};
    const float k = math::two_pi / 16.0f;
    const float omega = std::sqrt(9.81f * k);
    for (const float time : {0.0f, 1.25f, 7.5f})
    {
        for (const float y : {-3.0f, 0.0f, 2.5f, 11.0f})
        {
            const float phase = k * y - omega * time;
            const rendering_engine::water_surface_sample sample =
                rendering_engine::water_surface_at(waves, math::vec2{40.0f, y}, time);
            CHECK(sample.height == doctest::Approx(0.5f * std::sin(phase)).epsilon(1e-4));
            // The slope along +Y is k A cos, the normal leaning against it.
            const float slope = k * 0.5f * std::cos(phase);
            CHECK(sample.normal.y == doctest::Approx(-slope / std::sqrt(1.0f + slope * slope)).epsilon(1e-4));
            CHECK(sample.normal.x == doctest::Approx(0.0f));
        }
    }
    // A crest moves on by its phase speed, w / k.
    const float speed = omega / k;
    const float later = rendering_engine::water_surface_at(waves, math::vec2{0.0f, 4.0f + speed * 2.0f}, 2.0f).height;
    CHECK(
        later ==
        doctest::Approx(rendering_engine::water_surface_at(waves, math::vec2{0.0f, 4.0f}, 0.0f).height).epsilon(1e-3));
}

TEST_CASE("water waves: the crests are kept from looping over")
{
    // The shortest wave raised until the crests together would sharpen past the bound.
    rendering_engine::water_wave_set waves = choppy();
    waves[2].amplitude = 0.35f;
    float crest = 0.0f;
    float wanted = 0.0f;
    for (const rendering_engine::water_wave_term& term : rendering_engine::water_wave_terms(waves))
    {
        crest += term.wavenumber * term.horizontal;
    }
    for (const rendering_engine::gerstner_wave& wave : waves)
    {
        wanted += wave.wavelength > 0.0f ? math::two_pi / wave.wavelength * wave.steepness * wave.amplitude : 0.0f;
    }
    REQUIRE(wanted > rendering_engine::water_max_crest);
    CHECK(crest == doctest::Approx(rendering_engine::water_max_crest));

    // A wave turned off adds nothing.
    rendering_engine::water_wave_set off = waves;
    off[1].amplitude = 0.0f;
    off[2].wavelength = 0.0f;
    const auto terms = rendering_engine::water_wave_terms(off);
    CHECK(terms[1].wavenumber == 0.0f);
    CHECK(terms[2].amplitude == 0.0f);
    CHECK(rendering_engine::water_wave_reach(off).y == doctest::Approx(0.6f));
}

TEST_CASE("water waves: the height over a point is that of the moved point landing on it")
{
    const rendering_engine::water_wave_set waves = choppy();
    const math::vec2 reach = rendering_engine::water_wave_reach(waves);
    for (int i = 0; i < 64; ++i)
    {
        const math::vec2 still{-30.0f + 1.7f * static_cast<float>(i), 9.0f - 0.9f * static_cast<float>(i % 13)};
        const float time = 0.37f * static_cast<float>(i);
        const rendering_engine::water_displacement moved = rendering_engine::water_displace(waves, still, time);
        CHECK(std::fabs(moved.offset.x) <= reach.x + 1e-4f);
        CHECK(std::fabs(moved.offset.z) <= reach.y + 1e-4f);
        const math::vec2 landed{still.x + moved.offset.x, still.y + moved.offset.y};
        const rendering_engine::water_surface_sample sample = rendering_engine::water_surface_at(waves, landed, time);
        CHECK(sample.height == doctest::Approx(moved.offset.z).epsilon(1e-3));
        CHECK(sample.normal.x == doctest::Approx(moved.normal.x).epsilon(1e-3));
        CHECK(sample.normal.y == doctest::Approx(moved.normal.y).epsilon(1e-3));
        CHECK(sample.normal.z == doctest::Approx(moved.normal.z).epsilon(1e-3));
        CHECK(math::length(sample.normal) == doctest::Approx(1.0f));
    }
}

TEST_CASE("water grids: a lake's covers its size, an ocean's grows from its centre")
{
    const math::vec2 reach{0.4f, 0.75f};
    const assets::mesh_data lake = rendering_engine::build_water_lake_grid(math::vec2{20.0f, 10.0f}, 0.5f, reach);
    REQUIRE(lake.format == assets::vertex_format::position_uv_normal);
    CHECK(vertex_count(lake) == 41u * 21u);
    CHECK(lake.indices.size() == 40u * 20u * 6u);
    REQUIRE(lake.bounds.has_value());
    CHECK(lake.bounds->min.x == doctest::Approx(-10.4f));
    CHECK(lake.bounds->max.y == doctest::Approx(5.4f));
    CHECK(lake.bounds->min.z == doctest::Approx(-0.75f));
    CHECK(lake.bounds->max.z == doctest::Approx(0.75f));
    CHECK(vertex_at(lake, 0).uv.x == doctest::Approx(0.5f));
    CHECK(vertex_at(lake, 0).normal.z == doctest::Approx(1.0f));
    // A lake too large for its cells is split into the most it may have.
    const assets::mesh_data wide = rendering_engine::build_water_lake_grid(math::vec2{1000.0f, 1.0f}, 0.5f, reach);
    CHECK(vertex_count(wide) == (rendering_engine::water_lake_max_cells + 1u) * 3u);
    CHECK(vertex_at(wide, 0).uv.x == doctest::Approx(1000.0f / rendering_engine::water_lake_max_cells));
    CHECK(vertex_count(rendering_engine::build_water_lake_grid(math::vec2{0.0f, 1.0f}, 0.5f, reach)) == 0u);

    const assets::mesh_data ocean = rendering_engine::build_water_ocean_grid(4000.0f, 1.0f, reach);
    const uint32_t row = 2u * rendering_engine::water_ocean_half_cells + 1u;
    REQUIRE(vertex_count(ocean) == row * row);
    CHECK(ocean.bounds->max.x == doctest::Approx(2000.4f));
    // The centre row's cells, finest at the middle and growing outwards.
    const uint32_t centre = rendering_engine::water_ocean_half_cells * row;
    float previous = 0.0f;
    for (uint32_t i = rendering_engine::water_ocean_half_cells; i + 1u < row; ++i)
    {
        const float cell = vertex_at(ocean, centre + i + 1u).pos.x - vertex_at(ocean, centre + i).pos.x;
        CHECK(cell >= previous);
        previous = cell;
    }
    CHECK(vertex_at(ocean, centre + rendering_engine::water_ocean_half_cells + 1u).pos.x ==
          doctest::Approx(1.0f).epsilon(0.01));
    CHECK(vertex_at(ocean, centre + rendering_engine::water_ocean_half_cells).uv.x == doctest::Approx(1.0f));
    CHECK(vertex_at(ocean, centre + row - 1u).uv.x > 50.0f);
}

TEST_CASE("water material: the template draws transparent over the scene behind, lit with the scene's environment")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);

    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::water_material_template(rendering_engine::gpu::bind_group_layout{});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());
    CHECK(descriptor.textures.size() == 3);
    CHECK(descriptor.reads_scene_color);

    CHECK(library.find_template("water") == nullptr);
    const std::shared_ptr<rendering_engine::material_template> tmpl =
        rendering_engine::water_material_template(library);
    REQUIRE(tmpl != nullptr);
    CHECK(rendering_engine::water_material_template(library) == tmpl);
    CHECK_FALSE(tmpl->has_shadow_caster());
    CHECK_FALSE(tmpl->order_independent());
    CHECK_FALSE(tmpl->descriptor().translucent_shadow);

    {
        std::unique_ptr<rendering_engine::material> water = library.create_material("water");
        REQUIRE(water != nullptr);
        CHECK(water->params().transparent);
        CHECK(water->required_vertex_format() == assets::vertex_format::position_uv_normal);
        CHECK(water->pipeline().valid());

        rendering_engine::set_water_waves(*water, choppy());
        const auto terms = rendering_engine::water_wave_terms(choppy());
        const std::optional<math::vec4> wave1 = water->parameter("wave1");
        REQUIRE(wave1.has_value());
        CHECK(wave1->x == doctest::Approx(terms[1].direction.x));
        CHECK(wave1->z == doctest::Approx(terms[1].wavenumber));
        CHECK(wave1->w == doctest::Approx(0.35f));
        const std::optional<math::vec4> horizontal = water->parameter("wave_horizontal");
        REQUIRE(horizontal.has_value());
        CHECK(horizontal->y == doctest::Approx(terms[1].horizontal));
        CHECK(water->parameter("wave3")->z == 0.0f);

        rendering_engine::water_look look{};
        look.body = math::vec4{0.1f, 0.2f, 0.3f, 0.4f};
        look.roughness = 0.2f;
        look.refraction = 0.05f;
        look.absorption = math::vec3{0.7f, 0.2f, 0.1f};
        look.foam_width = 1.5f;
        look.foam_strength = 0.25f;
        rendering_engine::set_water_look(*water, look);
        CHECK(water->parameter("body")->z == doctest::Approx(0.3f));
        CHECK(water->parameter("surface")->x == doctest::Approx(0.2f));
        CHECK(water->parameter("surface")->w == doctest::Approx(0.05f));
        CHECK(water->parameter("absorption")->x == doctest::Approx(0.7f));
        CHECK(water->parameter("absorption")->z == doctest::Approx(0.1f));
        CHECK(water->parameter("foam")->x == doctest::Approx(1.5f));
        CHECK(water->parameter("foam")->y == doctest::Approx(0.25f));
        CHECK(water->parameter("clock")->x == 0.0f);
        rendering_engine::set_water_clock(*water, 12.5);
        CHECK(water->parameter("clock")->x == doctest::Approx(12.5f));

        // Without fog, the variant leaves the fog out.
        rendering_engine::material_params params = water->params();
        params.fog = false;
        water->set_params(params);
        CHECK(water->pipeline().valid());
        CHECK(device.pipeline_errors().empty());
    }
    library.quit();
}

TEST_CASE("water renderer: a lake is placed by its node, an ocean follows the viewer a cell at a time")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);
    REQUIRE(rendering_engine::water_material_template(library) != nullptr);
    std::unique_ptr<rendering_engine::material> water = library.create_material("water");
    REQUIRE(water != nullptr);

    {
        rendering_engine::render_world world;
        rendering_engine::water_renderer renderer;
        const math::mat4 placed = math::translate(math::vec3{10.0f, -4.0f, 2.0f});
        rendering_engine::water_draw_settings settings{};
        settings.size = math::vec2{8.0f, 6.0f};
        settings.cell_size = 1.0f;

        // Without a material it draws nothing.
        renderer.update(world, device, placed, math::vec3{0.0f}, settings);
        CHECK_FALSE(renderer.drawn());

        renderer.set_material(water.get());
        renderer.update(world, device, placed, math::vec3{0.0f}, settings);
        REQUIRE(renderer.drawn());
        REQUIRE(world.meshes().size() == 1);
        const rendering_engine::mesh_proxy& lake = world.meshes()[0];
        CHECK(lake.source.mat == water.get());
        CHECK_FALSE(lake.source.casts_shadow);
        CHECK(lake.world.data()[12] == doctest::Approx(10.0f));
        CHECK(lake.source.mesh->vertex_count == 9u * 7u);

        // An ocean is drawn around the viewer, at the node's height, to the nearest cell.
        settings.body = rendering_engine::water_body::ocean;
        settings.size = math::vec2{1000.0f, 1000.0f};
        renderer.update(world, device, placed, math::vec3{103.4f, -55.6f, 30.0f}, settings);
        REQUIRE(world.meshes().size() == 1);
        const float* ocean = world.meshes()[0].world.data();
        CHECK(ocean[12] == doctest::Approx(103.0f));
        CHECK(ocean[13] == doctest::Approx(-56.0f));
        CHECK(ocean[14] == doctest::Approx(2.0f));
        renderer.update(world, device, placed, math::vec3{103.6f, -55.6f, 30.0f}, settings);
        CHECK(world.meshes()[0].world.data()[12] == doctest::Approx(104.0f));

        renderer.set_visible(world, false);
        CHECK_FALSE(world.meshes()[0].visible);
        renderer.release(world);
        CHECK_FALSE(renderer.drawn());
        CHECK(world.meshes().empty());
    }
    library.quit();
}
