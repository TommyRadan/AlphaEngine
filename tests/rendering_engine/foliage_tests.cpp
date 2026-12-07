// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/foliage.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/foliage/foliage_cells.hpp>
#include <rendering_engine/foliage/foliage_material.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A flat, level ground 1000 metres across centred on the origin.
    bool meadow(float x, float y, assets::foliage_ground& ground)
    {
        if (std::abs(x) > 500.0f || std::abs(y) > 500.0f)
        {
            return false;
        }
        ground.height = 0.0f;
        return true;
    }

    // The distance from @p point to the nearest point of @p box.
    float distance_to(const core::math::aabb& box, const core::math::vec3& point)
    {
        const float dx = std::max({box.min.x - point.x, 0.0f, point.x - box.max.x});
        const float dy = std::max({box.min.y - point.y, 0.0f, point.y - box.max.y});
        const float dz = std::max({box.min.z - point.z, 0.0f, point.z - box.max.z});
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    // The light and draw-data layouts the shadow passes build their casters
    // against.
    struct shadow_layouts
    {
        explicit shadow_layouts(rendering_engine::gpu::device& on) : device(&on)
        {
            rendering_engine::gpu::bind_group_layout_entry entry{0,
                                                                 rendering_engine::gpu::binding_kind::uniform_buffer};
            entry.has_dynamic_offset = true;
            rendering_engine::gpu::bind_group_layout_descriptor light_descriptor{};
            light_descriptor.entries.push_back(entry);
            light = on.create_bind_group_layout(light_descriptor);
            draw = on.create_bind_group_layout(rendering_engine::draw_data_layout_descriptor());
        }

        ~shadow_layouts()
        {
            device->destroy(light);
            device->destroy(draw);
        }

        shadow_layouts(const shadow_layouts&) = delete;
        shadow_layouts& operator=(const shadow_layouts&) = delete;
        shadow_layouts(shadow_layouts&&) = delete;
        shadow_layouts& operator=(shadow_layouts&&) = delete;

        rendering_engine::gpu::device* device;
        rendering_engine::gpu::bind_group_layout light{};
        rendering_engine::gpu::bind_group_layout draw{};
    };
} // namespace

TEST_CASE("foliage picks a level of detail by distance, holding it near a switch")
{
    rendering_engine::foliage_lod_distances lods;
    lods.levels = 3;
    lods.switch_distance = {20.0f, 60.0f, 0.0f};
    lods.cull_distance = 150.0f;
    lods.hysteresis = 0.1f;
    constexpr uint8_t culled = rendering_engine::foliage_culled;

    CHECK(rendering_engine::select_foliage_level(5.0f, lods, culled) == 0);
    CHECK(rendering_engine::select_foliage_level(40.0f, lods, culled) == 1);
    CHECK(rendering_engine::select_foliage_level(100.0f, lods, culled) == 2);
    CHECK(rendering_engine::select_foliage_level(200.0f, lods, culled) == culled);

    // Leaving a level takes a tenth of the distance beyond its switch...
    CHECK(rendering_engine::select_foliage_level(21.0f, lods, 0) == 0);
    CHECK(rendering_engine::select_foliage_level(23.0f, lods, 0) == 1);
    CHECK(rendering_engine::select_foliage_level(160.0f, lods, 2) == 2);
    CHECK(rendering_engine::select_foliage_level(170.0f, lods, 2) == culled);
    // ... and coming back a tenth of it within.
    CHECK(rendering_engine::select_foliage_level(19.0f, lods, 1) == 1);
    CHECK(rendering_engine::select_foliage_level(17.0f, lods, 1) == 0);
    CHECK(rendering_engine::select_foliage_level(140.0f, lods, culled) == culled);
    CHECK(rendering_engine::select_foliage_level(130.0f, lods, culled) == 2);

    // A single level is drawn up to the draw distance alone.
    lods.levels = 1;
    CHECK(rendering_engine::select_foliage_level(100.0f, lods, culled) == 0);
    CHECK(rendering_engine::select_foliage_level(200.0f, lods, 0) == culled);
}

TEST_CASE("foliage buckets plants into cells by type, row and column")
{
    const std::vector<assets::foliage_instance> plants{
        {core::math::vec3{1.0f, 1.0f, 0.0f}, 0.0f, 1.0f, 0},
        {core::math::vec3{12.0f, 1.0f, 0.0f}, 0.0f, 2.0f, 0},
        {core::math::vec3{2.0f, 3.0f, 1.0f}, 1.0f, 1.0f, 0},
        {core::math::vec3{-3.0f, -1.0f, 0.0f}, 0.0f, 1.0f, 1},
        {core::math::vec3{5.0f, 5.0f, 0.0f}, 0.0f, 1.0f, 2},
        {core::math::vec3{4.0f, -9.0f, 0.0f}, 0.0f, 1.0f, 0},
    };
    // Type 0 a box 1 wide and 2 high, type 1 4 wide; no type 2.
    const std::array<core::math::aabb, 2> bounds{
        core::math::aabb{core::math::vec3{-0.5f, -0.5f, 0.0f}, core::math::vec3{0.5f, 0.5f, 2.0f}},
        core::math::aabb{core::math::vec3{-2.0f, -2.0f, 0.0f}, core::math::vec3{2.0f, 2.0f, 1.0f}}};

    rendering_engine::foliage_cell_grid grid;
    grid.build(plants, bounds, 10.0f);
    CHECK(grid.cell_size() == 10.0f);
    const auto cells = grid.cells();
    REQUIRE(cells.size() == 4);

    // Type 0: the row below the origin, then the two cells of row 0.
    CHECK(cells[0].type == 0);
    CHECK(cells[0].row == -1);
    CHECK(cells[0].column == 0);
    CHECK(cells[0].count == 1);
    CHECK(cells[1].row == 0);
    CHECK(cells[1].column == 0);
    CHECK(cells[1].count == 2);
    CHECK(cells[2].row == 0);
    CHECK(cells[2].column == 1);
    CHECK(cells[3].type == 1);
    CHECK(cells[3].column == -1);

    // The plants, cell after cell, keeping their order within one; the
    // type past the bounds is left out.
    const auto order = grid.order();
    REQUIRE(order.size() == 5);
    CHECK(std::vector<uint32_t>(order.begin(), order.end()) == std::vector<uint32_t>{5, 0, 2, 1, 3});

    // The cell of two holds both plants' boxes, whatever way they turn: a
    // radius of sqrt(0.5) across X and Y.
    const core::math::aabb& both = cells[1].bounds;
    CHECK(both.min.x == doctest::Approx(1.0f - std::sqrt(0.5f)));
    CHECK(both.max.y == doctest::Approx(3.0f + std::sqrt(0.5f)));
    CHECK(both.min.z == doctest::Approx(0.0f));
    CHECK(both.max.z == doctest::Approx(3.0f));
    // The plant scaled twice over reaches twice as far and high.
    CHECK(cells[2].bounds.max.x == doctest::Approx(12.0f + 2.0f * std::sqrt(0.5f)));
    CHECK(cells[2].bounds.max.z == doctest::Approx(4.0f));

    grid.build(plants, bounds, 0.0f);
    CHECK(grid.cells().empty());
}

TEST_CASE("foliage culls and picks the levels of a million plants")
{
    // Grass and trees over a square kilometre: a million plants.
    std::array<assets::foliage_scatter_rule, 2> rules{};
    rules[0].type = 0;
    rules[0].density = 0.9f;
    rules[0].seed = 1;
    rules[1].type = 1;
    rules[1].density = 0.1f;
    rules[1].min_scale = 0.8f;
    rules[1].max_scale = 1.25f;
    rules[1].seed = 2;
    const auto scatter_start = std::chrono::steady_clock::now();
    const std::vector<assets::foliage_instance> plants = assets::scatter_foliage(
        meadow, rules, assets::foliage_area{core::math::vec2{-500.0f, -500.0f}, core::math::vec2{500.0f, 500.0f}});
    const auto build_start = std::chrono::steady_clock::now();
    REQUIRE(plants.size() > 990000);
    REQUIRE(plants.size() < 1010000);

    // Grass half a metre across and high, trees 6 across and 12 high.
    const std::array<core::math::aabb, 2> bounds{
        core::math::aabb{core::math::vec3{-0.25f, -0.25f, 0.0f}, core::math::vec3{0.25f, 0.25f, 0.5f}},
        core::math::aabb{core::math::vec3{-3.0f, -3.0f, 0.0f}, core::math::vec3{3.0f, 3.0f, 12.0f}}};
    rendering_engine::foliage_cell_grid grid;
    grid.build(plants, bounds, 32.0f);
    const auto select_start = std::chrono::steady_clock::now();
    REQUIRE(grid.order().size() == plants.size());

    // Grass in two levels to 80 metres, trees in three to 400.
    std::array<rendering_engine::foliage_lod_distances, 2> lods{};
    lods[0].levels = 2;
    lods[0].switch_distance = {30.0f, 0.0f, 0.0f};
    lods[0].cull_distance = 80.0f;
    lods[1].levels = 3;
    lods[1].switch_distance = {60.0f, 150.0f, 0.0f};
    lods[1].cull_distance = 400.0f;

    const core::math::vec3 viewer{120.0f, -40.0f, 1.8f};
    std::vector<uint8_t> levels(grid.cells().size(), rendering_engine::foliage_culled);
    const rendering_engine::foliage_selection selection =
        rendering_engine::select_foliage_cells(grid.cells(), lods, viewer, levels);
    const auto select_end = std::chrono::steady_clock::now();

    using milliseconds = std::chrono::duration<double, std::milli>;
    MESSAGE("a million plants: scattered in "
            << milliseconds(build_start - scatter_start).count() << " ms, bucketed into " << grid.cells().size()
            << " cells in " << milliseconds(select_start - build_start).count() << " ms, picked in "
            << milliseconds(select_end - select_start).count() << " ms: " << selection.instances_drawn << " drawn in "
            << selection.cells_drawn << " cells, " << selection.instances_culled << " culled");

    CHECK(selection.instances_drawn + selection.instances_culled == plants.size());
    CHECK(selection.cells_drawn + selection.cells_culled == grid.cells().size());
    uint64_t by_level = 0;
    for (const uint64_t count : selection.instances_per_level)
    {
        by_level += count;
    }
    CHECK(by_level == selection.instances_drawn);
    // Far fewer drawn than stand: the grass within some 80 metres and the
    // trees within some 400, with the cells' slop.
    CHECK(selection.instances_drawn < plants.size() / 4);
    CHECK(selection.instances_per_level[2] > 0);
    CHECK(selection.instances_per_level[3] == 0);

    // Every cell's level is the one its nearest point calls for, and a
    // culled cell's plants are all past their draw distance, a drawn one's
    // nearest point within it.
    uint64_t checked = 0;
    for (std::size_t i = 0; i < grid.cells().size(); ++i)
    {
        const rendering_engine::foliage_cell& cell = grid.cells()[i];
        const rendering_engine::foliage_lod_distances& type = lods[cell.type];
        const float nearest = distance_to(cell.bounds, viewer);
        CHECK(levels[i] == rendering_engine::select_foliage_level(nearest, type, rendering_engine::foliage_culled));
        if (levels[i] == rendering_engine::foliage_culled)
        {
            for (uint32_t k = 0; k < cell.count; ++k)
            {
                const assets::foliage_instance& plant = plants[grid.order()[cell.first + k]];
                if (core::math::distance(plant.position, viewer) <= type.cull_distance * (1.0f - type.hysteresis))
                {
                    FAIL("a plant within its draw distance is culled");
                }
                ++checked;
            }
        }
        else
        {
            CHECK(nearest <= type.cull_distance);
            CHECK(levels[i] < type.levels);
        }
    }
    CHECK(checked == selection.instances_culled);

    // Picked again from where it stands, nothing changes; and a viewer
    // stepping back and forth by less than the hysteresis flips no cell
    // back and forth.
    const std::vector<uint8_t> first = levels;
    rendering_engine::select_foliage_cells(grid.cells(), lods, viewer, levels);
    CHECK(levels == first);
    const core::math::vec3 stepped{120.5f, -40.0f, 1.8f};
    rendering_engine::select_foliage_cells(grid.cells(), lods, stepped, levels);
    const std::vector<uint8_t> at_step = levels;
    rendering_engine::select_foliage_cells(grid.cells(), lods, viewer, levels);
    const std::vector<uint8_t> back = levels;
    rendering_engine::select_foliage_cells(grid.cells(), lods, stepped, levels);
    CHECK(levels == at_step);
    rendering_engine::select_foliage_cells(grid.cells(), lods, viewer, levels);
    CHECK(levels == back);
}

TEST_CASE("foliage material: instanced, cut out, swaying, and its shadow caster sways alike")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);

    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::foliage_material_template(rendering_engine::gpu::bind_group_layout{});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());

    CHECK(library.find_template(rendering_engine::foliage_material_names::template_name) == nullptr);
    const std::shared_ptr<rendering_engine::material_template> tmpl =
        rendering_engine::foliage_material_template(library);
    REQUIRE(tmpl != nullptr);
    CHECK(rendering_engine::foliage_material_template(library) == tmpl);
    CHECK(tmpl->has_shadow_caster());

    {
        std::unique_ptr<rendering_engine::material> plant = rendering_engine::make_foliage_material(tmpl);
        REQUIRE(plant != nullptr);
        CHECK(plant->has_keyword("INSTANCED"));
        CHECK(plant->is_alpha_tested());
        CHECK(plant->params().double_sided);
        CHECK_FALSE(plant->draws_in_depth_prepass());
        CHECK(plant->required_vertex_format() == assets::vertex_format::position_uv_normal);
        CHECK(plant->pipeline().valid());

        rendering_engine::set_foliage_wind(*plant,
                                           rendering_engine::foliage_wind{core::math::vec2{0.0f, 2.0f}, 0.3f, 0.5f});
        const std::optional<core::math::vec4> wind = plant->parameter(rendering_engine::foliage_material_names::wind);
        REQUIRE(wind.has_value());
        CHECK(wind->x == doctest::Approx(0.0f));
        CHECK(wind->y == doctest::Approx(1.0f));
        CHECK(wind->z == doctest::Approx(0.3f));
        CHECK(wind->w == doctest::Approx(0.5f));

        // Its instanced draws cast through its own caster, which compiles
        // with the instance stream and the wind.
        const shadow_layouts shadow{device};
        rendering_engine::alpha_tested_shadow_pipeline alpha =
            rendering_engine::make_alpha_tested_shadow_pipeline(shadow.light, shadow.draw, {}, {}, {}, {});
        rendering_engine::gpu::buffer_descriptor stream{};
        stream.size = 4 * sizeof(rendering_engine::mesh_instance);
        stream.usage = rendering_engine::gpu::buffer_usage_vertex;
        rendering_engine::draw_item item{};
        item.mat = plant.get();
        item.instance_buffer = device.create_buffer(stream);
        rendering_engine::prepare_alpha_tested_shadow_pipeline(device, alpha, item);
        REQUIRE(alpha.template_casters.size() == 1);
        CHECK(rendering_engine::alpha_tested_shadow_pipeline_for(alpha, item).valid());
        CHECK(device.pipeline_errors().empty());
        rendering_engine::destroy_alpha_tested_shadow_pipeline(device, alpha);
        device.destroy(item.instance_buffer);
    }
    library.quit();
}
