// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

#include <core/job_pool.hpp>
#include <core/math/aabb.hpp>
#include <core/math/frustum.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/scene_index.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::scene_index;
    using rendering_engine::scene_index_filter;

    struct item
    {
        math::aabb bounds{};
        uint32_t layer_mask{1};
        bool casts_shadow{true};
        bool present{false};
    };

    // A box of up to @p size per side somewhere in a cube of @p extent.
    math::aabb random_box(std::mt19937& rng, float extent, float size)
    {
        std::uniform_real_distribution<float> position(-extent, extent);
        std::uniform_real_distribution<float> side(0.0f, size);
        const math::vec3 min{position(rng), position(rng), position(rng)};
        return math::aabb{min, min + math::vec3{side(rng), side(rng), side(rng)}};
    }

    item random_item(std::mt19937& rng, float extent, float size)
    {
        item made{};
        made.bounds = random_box(rng, extent, size);
        made.layer_mask = 1u << (rng() % 3u);
        made.casts_shadow = (rng() % 4u) != 0;
        made.present = true;
        return made;
    }

    // What a query must mark: every present item that passes the filter and
    // whose box passes the test, found by testing each one.
    template<class Overlaps>
    std::vector<uint8_t> brute_force(const std::vector<item>& items,
                                     const Overlaps& overlaps,
                                     scene_index_filter filter,
                                     std::size_t capacity)
    {
        std::vector<uint8_t> marks(capacity, 0);
        for (std::size_t id = 0; id < items.size(); ++id)
        {
            const item& entry = items[id];
            if (!entry.present || (entry.layer_mask & filter.layer_mask) == 0 ||
                (filter.shadow_casters_only && !entry.casts_shadow))
            {
                continue;
            }
            marks[id] = overlaps(entry.bounds) ? 1 : 0;
        }
        return marks;
    }

    void insert_all(scene_index& index, const std::vector<item>& items)
    {
        for (std::size_t id = 0; id < items.size(); ++id)
        {
            if (items[id].present)
            {
                index.insert_or_update(
                    static_cast<uint32_t>(id), items[id].bounds, items[id].layer_mask, items[id].casts_shadow);
            }
        }
    }

    math::frustum camera_frustum(const math::vec3& eye, const math::vec3& target)
    {
        const math::mat4 view = math::look_at(eye, target, math::vec3{0.0f, 0.0f, 1.0f});
        const math::mat4 projection = math::perspective_reversed(1.0f, 16.0f / 9.0f, 0.1f, 60.0f);
        return math::frustum::from_view_projection(projection * view);
    }

    rendering_engine::mesh_description bounded_mesh(const math::aabb& bounds)
    {
        rendering_engine::mesh_description description{};
        description.bounds = bounds;
        description.check_format = false;
        return description;
    }
} // namespace

TEST_CASE("scene index: an empty index marks nothing")
{
    scene_index index;
    std::vector<uint8_t> marks{1, 1};
    index.query([](const math::aabb&) { return true; }, {}, nullptr, marks);
    CHECK(marks.empty());
    CHECK(index.height() == 0);
    CHECK(index.validate());
}

TEST_CASE("scene index: box and frustum queries mark exactly what testing every item marks")
{
    std::mt19937 rng(7);
    std::vector<item> items(2000);
    for (item& entry : items)
    {
        entry = random_item(rng, 50.0f, 4.0f);
    }
    scene_index index;
    insert_all(index, items);
    REQUIRE(index.validate());
    CHECK(index.size() == items.size());
    // Balanced: within the AVL bound of 1.44 log2(n + 2).
    CHECK(index.height() <= static_cast<int>(1.44 * std::log2(static_cast<double>(items.size()) + 2.0)) + 1);

    const math::aabb box{math::vec3{-10.0f, -20.0f, -5.0f}, math::vec3{15.0f, 5.0f, 30.0f}};
    const auto overlaps_box = [&box](const math::aabb& bounds) { return rendering_engine::boxes_overlap(bounds, box); };
    const math::frustum view = camera_frustum(math::vec3{-40.0f, -30.0f, 10.0f}, math::vec3{0.0f, 0.0f, 0.0f});
    const auto meets_view = [&view](const math::aabb& bounds) { return view.intersects(bounds); };

    for (const scene_index_filter filter : {scene_index_filter{},
                                            scene_index_filter{0b010u, false},
                                            scene_index_filter{0b101u, true},
                                            scene_index_filter{0b1000u, false}})
    {
        std::vector<uint8_t> marks;
        index.query(overlaps_box, filter, nullptr, marks);
        CHECK(marks == brute_force(items, overlaps_box, filter, index.id_capacity()));
        index.query(meets_view, filter, nullptr, marks);
        CHECK(marks == brute_force(items, meets_view, filter, index.id_capacity()));
    }
}

TEST_CASE("scene index: moves, flag changes and removals keep the tree valid and the queries exact")
{
    std::mt19937 rng(11);
    std::vector<item> items(1500);
    for (item& entry : items)
    {
        entry = random_item(rng, 40.0f, 3.0f);
    }
    scene_index index;
    insert_all(index, items);

    std::uniform_real_distribution<float> nudge(-0.05f, 0.05f);
    for (std::size_t id = 0; id < items.size(); ++id)
    {
        item& entry = items[id];
        switch (id % 5)
        {
        case 0:
            // A small move, which stays inside the fat box.
            entry.bounds.min += math::vec3{nudge(rng), nudge(rng), nudge(rng)};
            entry.bounds.max = entry.bounds.min + (items[id].bounds.max - items[id].bounds.min);
            break;
        case 1:
            // A jump across the world, which moves the leaf.
            entry.bounds = random_box(rng, 40.0f, 3.0f);
            break;
        case 2:
            // New flags in place.
            entry.layer_mask = 0b100u;
            entry.casts_shadow = !entry.casts_shadow;
            break;
        case 3:
            entry.present = false;
            index.remove(static_cast<uint32_t>(id));
            continue;
        default:
            continue;
        }
        index.insert_or_update(static_cast<uint32_t>(id), entry.bounds, entry.layer_mask, entry.casts_shadow);
    }
    REQUIRE(index.validate());
    CHECK(index.size() == items.size() - items.size() / 5);
    CHECK_FALSE(index.contains(3));
    CHECK(index.contains(4));

    // Removing an id twice, or one never inserted, changes nothing.
    index.remove(3);
    index.remove(1'000'000);
    CHECK(index.validate());

    const math::frustum view = camera_frustum(math::vec3{30.0f, 30.0f, 20.0f}, math::vec3{0.0f, 0.0f, 0.0f});
    const auto meets_view = [&view](const math::aabb& bounds) { return view.intersects(bounds); };
    for (const scene_index_filter filter : {scene_index_filter{}, scene_index_filter{0b100u, true}})
    {
        std::vector<uint8_t> marks;
        index.query(meets_view, filter, nullptr, marks);
        CHECK(marks == brute_force(items, meets_view, filter, index.id_capacity()));
    }

    for (std::size_t id = 0; id < items.size(); ++id)
    {
        index.remove(static_cast<uint32_t>(id));
    }
    CHECK(index.size() == 0);
    CHECK(index.height() == 0);
    CHECK(index.validate());
}

TEST_CASE("scene index: a query split over the job pool marks what a walk on one thread marks")
{
    std::mt19937 rng(3);
    std::vector<item> items(scene_index::parallel_threshold * 3);
    for (item& entry : items)
    {
        entry = random_item(rng, 200.0f, 5.0f);
    }
    scene_index index;
    insert_all(index, items);

    core::job_pool jobs;
    const math::frustum view = camera_frustum(math::vec3{-150.0f, 0.0f, 30.0f}, math::vec3{0.0f, 0.0f, 0.0f});
    const auto meets_view = [&view](const math::aabb& bounds) { return view.intersects(bounds); };
    for (const scene_index_filter filter : {scene_index_filter{}, scene_index_filter{0b001u, true}})
    {
        std::vector<uint8_t> parallel;
        std::vector<uint8_t> serial;
        index.query(meets_view, filter, &jobs, parallel);
        index.query(meets_view, filter, nullptr, serial);
        CHECK(parallel == serial);
        CHECK(parallel == brute_force(items, meets_view, filter, index.id_capacity()));
    }
}

TEST_CASE("scene index: the render world indexes its scene proxies from the dirty list")
{
    rendering_engine::render_world world;
    const math::aabb unit{math::vec3{-0.5f, -0.5f, -0.5f}, math::vec3{0.5f, 0.5f, 0.5f}};

    const auto near_mesh = world.create_mesh(bounded_mesh(unit), math::translate(math::vec3{0.0f, 0.0f, 0.0f}));
    const auto far_mesh = world.create_mesh(bounded_mesh(unit), math::translate(math::vec3{100.0f, 0.0f, 0.0f}));
    rendering_engine::mesh_description unbounded = bounded_mesh(unit);
    unbounded.bounds.reset();
    const auto unbounded_mesh = world.create_mesh(unbounded, math::translate(math::vec3{0.0f, 0.0f, 0.0f}));
    rendering_engine::mesh_description overlay = bounded_mesh(unit);
    overlay.overlay = true;
    const auto overlay_mesh = world.create_mesh(overlay, math::translate(math::vec3{0.0f, 0.0f, 0.0f}));

    // Nothing reaches the index before the update.
    CHECK(world.spatial_index().size() == 0);
    world.update_spatial_index();
    CHECK(world.spatial_index().size() == 2);
    CHECK(world.mesh(near_mesh)->cull_bounded);
    CHECK(world.mesh(far_mesh)->cull_bounds.min == math::vec3{99.5f, -0.5f, -0.5f});
    CHECK_FALSE(world.mesh(unbounded_mesh)->cull_bounded);
    // An overlay proxy has a culling box, but is never culled, so it stays
    // out of the index.
    CHECK(world.mesh(overlay_mesh)->cull_bounded);
    CHECK_FALSE(world.spatial_index().contains(overlay_mesh.index));

    const math::aabb around_origin{math::vec3{-2.0f, -2.0f, -2.0f}, math::vec3{2.0f, 2.0f, 2.0f}};
    std::vector<rendering_engine::mesh_proxy_handle> found;
    world.query_meshes(around_origin, found);
    CHECK(found == std::vector<rendering_engine::mesh_proxy_handle>{near_mesh});

    // A move is picked up by the next query.
    world.set_mesh_world(far_mesh, math::translate(math::vec3{1.0f, 0.0f, 0.0f}));
    world.query_meshes(around_origin, found);
    CHECK(found == std::vector<rendering_engine::mesh_proxy_handle>{near_mesh, far_mesh});

    // A layer filter leaves out proxies on other layers.
    rendering_engine::mesh_description editor_only = bounded_mesh(unit);
    editor_only.layer_mask = rendering_engine::layer_editor;
    world.set_mesh_source(near_mesh, editor_only);
    world.query_meshes(around_origin, found, scene_index_filter{rendering_engine::layer_default, false});
    CHECK(found == std::vector<rendering_engine::mesh_proxy_handle>{far_mesh});

    // A destroyed proxy leaves the index, and one created in its slot in
    // the same update takes its place under the new handle.
    world.destroy_mesh(far_mesh);
    const auto reused = world.create_mesh(bounded_mesh(unit), math::translate(math::vec3{0.0f, 1.0f, 0.0f}));
    CHECK(reused.index == far_mesh.index);
    world.query_meshes(around_origin, found);
    CHECK(found == std::vector<rendering_engine::mesh_proxy_handle>{near_mesh, reused});
    CHECK(world.spatial_index().validate());

    // A frustum query reports what a camera with that frustum keeps.
    const math::frustum view = camera_frustum(math::vec3{-10.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 0.0f});
    world.query_meshes(view, found);
    CHECK(found == std::vector<rendering_engine::mesh_proxy_handle>{near_mesh, reused});
    const math::frustum away = camera_frustum(math::vec3{-10.0f, 0.0f, 0.0f}, math::vec3{-20.0f, 0.0f, 0.0f});
    world.query_meshes(away, found);
    CHECK(found.empty());
}
