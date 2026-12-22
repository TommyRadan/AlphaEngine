// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/draw_records.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::draw_record_table;

    rendering_engine::gpu_draw_data placed_at(float x)
    {
        const math::mat4 model = math::translate(math::vec3{x, 0.0f, 0.0f});
        return rendering_engine::make_draw_data(model, rendering_engine::normal_matrix(model), model);
    }

    std::vector<draw_record_table::range> take(draw_record_table& table, uint32_t merge_gap)
    {
        std::vector<draw_record_table::range> ranges;
        table.take_dirty_ranges(ranges, merge_gap);
        return ranges;
    }
} // namespace

TEST_CASE("draw records: only records that change become dirty")
{
    draw_record_table table;
    table.reserve_slots(8);
    CHECK(table.slot_count() == 8);
    take(table, 0);
    CHECK(table.dirty_count() == 0);

    CHECK(table.write(3, placed_at(1.0f)));
    CHECK(table.write(3, placed_at(2.0f)));
    // An equal record leaves the slot as it is.
    CHECK_FALSE(table.write(5, rendering_engine::gpu_draw_data{}));
    CHECK(table.dirty_count() == 1);
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{3, 4}});
    CHECK(table.at(3).model == placed_at(2.0f).model);

    // Clean after the take; rewriting what is stored keeps it clean.
    CHECK_FALSE(table.write(3, placed_at(2.0f)));
    CHECK(take(table, 0).empty());
}

TEST_CASE("draw records: a record whose lightmap alone moves becomes dirty")
{
    draw_record_table table;
    table.reserve_slots(1);
    rendering_engine::gpu_draw_data record = placed_at(1.0f);
    table.write(0, record);
    take(table, 0);

    record.lightmap_scale_offset = math::vec4{0.5f, 0.5f, 0.25f, 0.0f};
    CHECK(table.write(0, record));
    record.lightmap_page = 1;
    CHECK(table.write(0, record));
    record.lightmap_max_level = 3;
    CHECK(table.write(0, record));
    record.lightmap_uv_base = 12;
    CHECK(table.write(0, record));
    record.lightmap_fill = 0.5f;
    CHECK(table.write(0, record));
    CHECK_FALSE(table.write(0, record));
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{0, 1}});
}

TEST_CASE("draw records: dirty slots come out as ascending runs, merged across small gaps")
{
    draw_record_table table;
    table.reserve_slots(64);
    take(table, 0);
    for (const uint32_t slot : {40u, 2u, 3u, 7u, 4u, 20u, 41u})
    {
        table.write(slot, placed_at(static_cast<float>(slot) + 1.0f));
    }
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{2, 5}, {7, 8}, {20, 21}, {40, 42}});

    for (const uint32_t slot : {2u, 3u, 7u, 20u})
    {
        table.write(slot, placed_at(static_cast<float>(slot) + 100.0f));
    }
    // Slots 3 and 7 lie three clean slots apart: one run with a gap of 3.
    CHECK(take(table, 3) == std::vector<draw_record_table::range>{{2, 8}, {20, 21}});
}

TEST_CASE("draw records: a new slot is uploaded even when its record equals the default")
{
    // An object at the origin whose material has slot 0: its record is what
    // a new slot holds, but the buffer has nothing there.
    draw_record_table table;
    table.reserve_slots(2);
    table.write(0, rendering_engine::make_draw_data(math::mat4{1.0f}, math::mat4{1.0f}, math::mat4{1.0f}));
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{0, 2}});

    // The same for the slots a later object adds, and only for those.
    table.reserve_slots(3);
    table.write(2, rendering_engine::make_draw_data(math::mat4{1.0f}, math::mat4{1.0f}, math::mat4{1.0f}));
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{2, 3}});
}

TEST_CASE("draw records: growing keeps the records and marking all dirties every slot")
{
    draw_record_table table;
    table.reserve_slots(2);
    table.write(1, placed_at(5.0f));
    take(table, 0);
    table.reserve_slots(4);
    table.reserve_slots(3);
    CHECK(table.slot_count() == 4);
    CHECK(table.at(1).model == placed_at(5.0f).model);
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{2, 4}});
    table.mark_all();
    CHECK(take(table, 0) == std::vector<draw_record_table::range>{{0, 4}});
}

TEST_CASE("draw records: the render world reports each proxy it took in as changed until cleared")
{
    rendering_engine::render_world world;
    rendering_engine::mesh_description description{};
    description.check_format = false;
    const auto first = world.create_mesh(description, math::mat4{1.0f});
    const auto second = world.create_mesh(description, math::mat4{1.0f});
    world.set_mesh_world(first, math::translate(math::vec3{1.0f, 0.0f, 0.0f}));
    CHECK(world.changed_meshes().empty());

    world.update_spatial_index();
    const std::vector<rendering_engine::mesh_proxy_handle> taken(world.changed_meshes().begin(),
                                                                 world.changed_meshes().end());
    CHECK(taken == std::vector<rendering_engine::mesh_proxy_handle>{first, second});
    CHECK_FALSE(world.all_meshes_changed());

    // Another update with nothing queued adds nothing; a change adds it.
    world.update_spatial_index();
    CHECK(world.changed_meshes().size() == 2);
    world.clear_changed_meshes();
    world.destroy_mesh(second);
    world.update_spatial_index();
    REQUIRE(world.changed_meshes().size() == 1);
    CHECK(world.changed_meshes()[0] == second);
    world.clear_changed_meshes();
    CHECK(world.changed_meshes().empty());
}

TEST_CASE("draw records: the material slot shares the flags word without touching the flags")
{
    rendering_engine::gpu_draw_data record = placed_at(1.0f);
    record.flags |= rendering_engine::draw_data_flags::skinned;
    const uint32_t flags = record.flags;
    CHECK(rendering_engine::draw_material_slot(record) == 0);

    rendering_engine::set_draw_material_slot(record, 12345);
    CHECK(rendering_engine::draw_material_slot(record) == 12345);
    CHECK((record.flags & 0xffu) == flags);

    rendering_engine::set_draw_material_slot(record, rendering_engine::draw_data_flags::max_material_slot);
    CHECK(rendering_engine::draw_material_slot(record) == rendering_engine::draw_data_flags::max_material_slot);
    CHECK((record.flags & 0xffu) == flags);

    // A record whose slot changed is a changed record.
    draw_record_table table;
    table.reserve_slots(1);
    table.write(0, record);
    CHECK_FALSE(take(table, 0).empty());
    rendering_engine::set_draw_material_slot(record, 7);
    CHECK(table.write(0, record));
}
