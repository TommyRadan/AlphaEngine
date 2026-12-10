// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <assets/mesh_distance_field.hpp>
#include <assets/mesh_generators.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/lighting/distance_field_atlas.hpp>
#include <rendering_engine/lighting/global_distance_field.hpp>
#include <rendering_engine/lighting/global_distance_field_volume.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/post/distance_field_debug_pass.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    namespace re = rendering_engine;
    namespace math = core::math;

    using chunk_key = std::tuple<int32_t, int32_t, int32_t>;

    chunk_key key_of(const re::distance_field_chunk& chunk)
    {
        return {chunk.x, chunk.y, chunk.z};
    }

    re::distance_field_instance instance_at(uint64_t key, const math::vec3& centre, float half, uint64_t revision = 1)
    {
        re::distance_field_instance instance{};
        instance.key = key;
        instance.revision = revision;
        instance.bounds = math::aabb{centre - math::vec3{half, half, half}, centre + math::vec3{half, half, half}};
        return instance;
    }
} // namespace

TEST_CASE("global distance field: each level's window holds the camera in its middle and doubles its extent")
{
    for (uint32_t level = 0; level < re::global_distance_field_levels; ++level)
    {
        CHECK(re::level_voxel(level) == doctest::Approx(re::global_distance_field_voxel * std::pow(2.0f, level)));
        CHECK(re::level_reach(level) ==
              doctest::Approx(re::global_distance_field_reach_cells * re::level_voxel(level)));
        for (const math::vec3 camera :
             {math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{13.3f, -7.9f, 2.2f}, math::vec3{-1000.0f, 512.5f, -0.01f}})
        {
            const re::distance_field_chunk window = re::level_window(camera, level);
            const float size = re::level_chunk_size(level);
            const auto own = static_cast<int32_t>(std::floor(camera.x / size));
            const auto half = static_cast<int32_t>(re::global_distance_field_chunks / 2);
            // The camera's chunk is one of the window's middle two.
            CHECK(own - window.x >= half - 1);
            CHECK(own - window.x <= half);
            const math::aabb first = re::chunk_bounds(window, level);
            CHECK(first.max.x - first.min.x == doctest::Approx(size));
        }
    }
}

TEST_CASE("global distance field: the chunks of a window take every slot once, wherever it lies")
{
    for (const re::distance_field_chunk window : {re::distance_field_chunk{0, 0, 0},
                                                  re::distance_field_chunk{-5, 3, 11},
                                                  re::distance_field_chunk{-100, -1, 7}})
    {
        std::set<uint32_t> slots;
        const auto count = static_cast<int32_t>(re::global_distance_field_chunks);
        for (int32_t z = window.z; z < window.z + count; ++z)
        {
            for (int32_t y = window.y; y < window.y + count; ++y)
            {
                for (int32_t x = window.x; x < window.x + count; ++x)
                {
                    const uint32_t slot = re::chunk_slot({x, y, z});
                    CHECK(slot < re::global_distance_field_chunks_per_level);
                    slots.insert(slot);
                }
            }
        }
        CHECK(slots.size() == re::global_distance_field_chunks_per_level);
    }
    // A cell's texel wraps, negative cells included.
    CHECK(re::cell_texel({-1, 0, 64}) == std::array<uint32_t, 3>{63, 0, 0});
    CHECK(re::cell_texel({-65, 130, 5}) == std::array<uint32_t, 3>{63, 2, 5});
}

TEST_CASE("global distance field: a window that moves exposes only the chunks it newly covers")
{
    const re::distance_field_chunk from{0, 0, 0};
    CHECK(re::exposed_chunks(from, from).empty());
    const std::vector<re::distance_field_chunk> step = re::exposed_chunks(from, {1, 0, 0});
    CHECK(step.size() == 64);
    for (const re::distance_field_chunk& chunk : step)
    {
        CHECK(chunk.x == 8);
        CHECK_FALSE(re::in_window(chunk, from));
    }
    CHECK(re::exposed_chunks(from, {1, 1, 0}).size() == 512 - 7 * 7 * 8);
    CHECK(re::exposed_chunks(from, {20, 0, 0}).size() == 512);
    // The chunks a moved window keeps keep their slots: a slot the window
    // covers twice would hold two chunks.
    std::set<uint32_t> exposed_slots;
    for (const re::distance_field_chunk& chunk : step)
    {
        exposed_slots.insert(re::chunk_slot(chunk));
    }
    for (int32_t z = 0; z < 8; ++z)
    {
        for (int32_t y = 0; y < 8; ++y)
        {
            for (int32_t x = 1; x < 8; ++x)
            {
                CHECK(exposed_slots.count(re::chunk_slot({x, y, z})) == 0);
            }
        }
    }
}

TEST_CASE("global distance field: a box reaches the chunks its bounds and the level's reach overlap")
{
    const re::distance_field_chunk window = re::level_window(math::vec3{0.0f, 0.0f, 0.0f}, 0);
    // A box of a quarter metre at the origin, grown by a metre of reach:
    // the 2 m chunks around the origin.
    const math::aabb box{math::vec3{-0.125f, -0.125f, -0.125f}, math::vec3{0.125f, 0.125f, 0.125f}};
    const std::vector<re::distance_field_chunk> reached = re::chunks_reached(box, 0, window);
    CHECK(reached.size() == 8);
    for (const re::distance_field_chunk& chunk : reached)
    {
        CHECK(re::instance_reaches(box, chunk, 0));
        CHECK(re::in_window(chunk, window));
    }
    CHECK_FALSE(re::instance_reaches(box, {3, 0, 0}, 0));
    // A box off the window reaches nothing of it.
    const math::aabb far{math::vec3{500.0f, 0.0f, 0.0f}, math::vec3{501.0f, 1.0f, 1.0f}};
    CHECK(re::chunks_reached(far, 0, window).empty());
}

TEST_CASE("global distance field: the plan composes everything once, then only what changes")
{
    re::global_distance_field_plan plan;
    const math::vec3 camera{0.0f, 0.0f, 0.0f};
    std::vector<re::distance_field_instance> instances{instance_at(1, math::vec3{1.0f, 0.0f, 0.0f}, 0.5f),
                                                       instance_at(2, math::vec3{-6.0f, 2.0f, 0.0f}, 0.5f)};
    const uint32_t everything = re::global_distance_field_levels * re::global_distance_field_chunks_per_level;
    plan.update(camera, instances, everything);
    CHECK(plan.updates().size() == everything);
    CHECK(plan.pending_chunks() == 0);
    for (uint32_t level = 0; level < re::global_distance_field_levels; ++level)
    {
        CHECK(plan.ready(level));
    }
    // Each chunk takes exactly the instances that reach it.
    for (const re::distance_field_chunk_update& update : plan.updates())
    {
        for (uint32_t i = 0; i < instances.size(); ++i)
        {
            const bool listed =
                std::find(plan.instance_list().begin() + update.first_instance,
                          plan.instance_list().begin() + update.first_instance + update.instance_count,
                          i) != plan.instance_list().begin() + update.first_instance + update.instance_count;
            CHECK(listed == re::instance_reaches(instances[i].bounds, update.chunk, update.level));
        }
    }

    // Nothing changed: nothing to compose.
    plan.update(camera, instances, everything);
    CHECK(plan.updates().empty());

    // A moved instance leaves the chunks it reached and reaches to compose,
    // at every level; the other instance's alone stay.
    instances[0] = instance_at(1, math::vec3{3.0f, 0.0f, 0.0f}, 0.5f, 2);
    // Stale chunks still hold their distances: the levels stay ready.
    plan.update(camera, instances, 0);
    CHECK(plan.pending_chunks() > 0);
    CHECK(plan.missing_chunks() == 0);
    for (uint32_t level = 0; level < re::global_distance_field_levels; ++level)
    {
        CHECK(plan.ready(level));
    }
    plan.update(camera, instances, everything);
    REQUIRE_FALSE(plan.updates().empty());
    std::set<std::tuple<uint32_t, chunk_key>> composed;
    for (const re::distance_field_chunk_update& update : plan.updates())
    {
        composed.insert({update.level, key_of(update.chunk)});
    }
    for (uint32_t level = 0; level < re::global_distance_field_levels; ++level)
    {
        for (const math::vec3 centre : {math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{3.0f, 0.0f, 0.0f}})
        {
            const math::aabb box{centre - math::vec3{0.5f, 0.5f, 0.5f}, centre + math::vec3{0.5f, 0.5f, 0.5f}};
            for (const re::distance_field_chunk& chunk : re::chunks_reached(box, level, plan.window(level)))
            {
                CHECK(composed.count({level, key_of(chunk)}) == 1);
            }
        }
    }
    CHECK(plan.updates().size() < everything / 4);

    // A removed instance leaves its chunks to compose as well.
    instances.erase(instances.begin() + 1);
    plan.update(camera, instances, everything);
    CHECK_FALSE(plan.updates().empty());
    for (const re::distance_field_chunk_update& update : plan.updates())
    {
        for (uint32_t i = update.first_instance; i < update.first_instance + update.instance_count; ++i)
        {
            CHECK(plan.instance_list()[i] < instances.size());
        }
    }
}

TEST_CASE("global distance field: the budget gives each level a share, the rest finest first, nearest first")
{
    re::global_distance_field_plan plan;
    const math::vec3 camera{0.3f, 0.2f, 0.1f};
    plan.update(camera, {}, 10);
    REQUIRE(plan.updates().size() == 10);
    // A share of two each, and the two left to the finest level, listed
    // level by level.
    std::array<uint32_t, re::global_distance_field_levels> per_level{};
    uint32_t previous_level = 0;
    float previous = 0.0f;
    for (const re::distance_field_chunk_update& update : plan.updates())
    {
        CHECK(update.level >= previous_level);
        if (update.level != previous_level)
        {
            previous = 0.0f;
            previous_level = update.level;
        }
        ++per_level[update.level];
        CHECK(update.instance_count == 0);
        const math::vec3 offset = re::chunk_bounds(update.chunk, update.level).center() - camera;
        const float distance = math::dot(offset, offset);
        CHECK(distance >= previous);
        previous = distance;
    }
    CHECK(per_level == std::array<uint32_t, re::global_distance_field_levels>{4, 2, 2, 2});
    CHECK_FALSE(plan.ready(0));
    CHECK(plan.pending_chunks() == re::global_distance_field_levels * re::global_distance_field_chunks_per_level - 10);
    // The rest comes over the following frames.
    uint32_t frames = 0;
    while (plan.pending_chunks() != 0 && frames < 1000)
    {
        plan.update(camera, {}, 64);
        ++frames;
    }
    CHECK(plan.pending_chunks() == 0);
    CHECK(frames == (re::global_distance_field_levels * re::global_distance_field_chunks_per_level - 10 + 63) / 64);
}

TEST_CASE("global distance field: a camera that moves a chunk composes the slab it exposes")
{
    re::global_distance_field_plan plan;
    plan.update(math::vec3{0.1f, 0.1f, 0.1f}, {}, 100000);
    REQUIRE(plan.pending_chunks() == 0);
    // A step of a level-0 chunk moves level 0's window alone.
    const math::vec3 moved{0.1f + re::level_chunk_size(0), 0.1f, 0.1f};
    plan.update(moved, {}, 100000);
    std::array<uint32_t, re::global_distance_field_levels> per_level{};
    for (const re::distance_field_chunk_update& update : plan.updates())
    {
        ++per_level[update.level];
    }
    CHECK(per_level[0] == 64);
    CHECK(per_level[1] + per_level[2] + per_level[3] <= 64);
    // A move within a chunk composes nothing.
    plan.update(moved + math::vec3{0.01f, 0.0f, 0.0f}, {}, 100000);
    CHECK(plan.updates().empty());
}

TEST_CASE("distance field atlas: a field's records, table and instances pack as the kernels read them")
{
    const assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{});
    const std::optional<assets::mesh_distance_field> field = assets::build_mesh_distance_field(box);
    REQUIRE(field.has_value());
    const re::gpu_distance_field_record record = re::pack_distance_field_record(*field, 77);
    CHECK(record.origin[0] == field->origin.x);
    CHECK(record.voxel_size == field->voxel_size);
    CHECK(record.bricks == field->bricks);
    CHECK(record.band == field->band);
    CHECK(record.table == 77);

    const std::vector<uint32_t> table = re::place_brick_table(*field, 1000);
    REQUIRE(table.size() == field->brick_table.size());
    for (std::size_t i = 0; i < table.size(); ++i)
    {
        const uint32_t original = field->brick_table[i];
        if ((original & assets::distance_field_uniform_brick) != 0)
        {
            CHECK(table[i] == original);
        }
        else
        {
            CHECK(table[i] == original + 1000);
        }
    }

    // An instance takes a world point into its mesh's space, and its scale
    // is the least of its axes'.
    math::mat4 world = math::translate(math::vec3{5.0f, 0.0f, -2.0f});
    world = world * math::scale(math::vec3{2.0f, 3.0f, 4.0f});
    const re::gpu_distance_field_instance instance = re::pack_distance_field_instance(world, 9);
    CHECK(instance.record == 9);
    CHECK(instance.scale == doctest::Approx(2.0f));
    const math::vec3 point{7.0f, 3.0f, 2.0f};
    const auto row = [&](std::size_t r)
    {
        return instance.world_to_object[r * 4 + 0] * point.x + instance.world_to_object[r * 4 + 1] * point.y +
               instance.world_to_object[r * 4 + 2] * point.z + instance.world_to_object[r * 4 + 3];
    };
    CHECK(row(0) == doctest::Approx(1.0f));
    CHECK(row(1) == doctest::Approx(1.0f));
    CHECK(row(2) == doctest::Approx(1.0f));
    const math::aabb bounds = re::distance_field_world_bounds(*field, world);
    CHECK(bounds.min.x == doctest::Approx(5.0f + 2.0f * field->grid_bounds().min.x));
}

TEST_CASE("global distance field: the kernel and the debug view are made against their layouts, and compose a field")
{
    rendering_engine::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    re::global_distance_field_volume volume{device, 1024};
    re::distance_field_debug_pass debug{device};
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    REQUIRE(volume.supported());
    // A distance and an instance a cell of each level.
    CHECK(volume.memory_bytes() >= 2u * 4u * 64u * 64u * 64u * sizeof(float));
    for (const re::gpu::texture instances : volume.data().instances)
    {
        CHECK(instances.valid());
    }

    // One placed box with a field.
    re::render_world world;
    auto mesh = std::make_shared<re::mesh_asset>(device);
    mesh->vertex_buffer.id = 1;
    mesh->index_buffer.id = 2;
    mesh->vertex_count = 24;
    mesh->index_count = 36;
    const assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{});
    mesh->distance_field = std::make_shared<const assets::mesh_distance_field>(*assets::build_mesh_distance_field(box));
    re::mesh_description description{};
    description.mesh = mesh;
    const re::mesh_proxy_handle proxy = world.create_mesh(description, math::translate(math::vec3{1.0f, 0.0f, 0.0f}));

    auto encoder = device.create_command_encoder();
    volume.update(world, math::vec3{0.0f, 0.0f, 0.0f}, *encoder);
    CHECK(volume.instance_count() == 1);
    CHECK(volume.atlas().fields() == 1);
    CHECK(volume.atlas().used_bricks() == mesh->distance_field->kept_bricks());
    // The first frame composes the budget's chunks, a share of every level,
    // one dispatch a level.
    CHECK(volume.plan().updates().size() == re::global_distance_field_chunk_budget);
    CHECK(device.dispatch_count() == re::global_distance_field_levels);
    CHECK(volume.data().ready == 0);
    for (const rendering_engine::gpu::texture level : volume.data().levels)
    {
        CHECK(level.valid());
    }

    // Once the mesh goes, its field leaves the atlas.
    world.destroy_mesh(proxy);
    description.mesh.reset();
    mesh.reset();
    volume.update(world, math::vec3{0.0f, 0.0f, 0.0f}, *encoder);
    CHECK(volume.atlas().fields() == 0);
    CHECK(volume.atlas().used_bricks() == 0);
    CHECK(device.pipeline_errors().empty());
}
