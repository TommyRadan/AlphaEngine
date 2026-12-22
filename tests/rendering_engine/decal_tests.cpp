// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/decals/decal.hpp>
#include <rendering_engine/decals/decal_atlas.hpp>
#include <rendering_engine/decals/decal_atlas_layers.hpp>
#include <rendering_engine/decals/decal_selection.hpp>
#include <rendering_engine/decals/packed_decals.hpp>
#include <rendering_engine/lighting/light_clusters.hpp>
#include <rendering_engine/render_world.hpp>

namespace math = core::math;
using rendering_engine::decal_proxy;
using rendering_engine::frame_decal;
using rendering_engine::view_decals;

namespace
{
    // A decal of @p size centred at @p position, facing along +X.
    decal_proxy decal_at(const math::vec3& position, const math::vec3& size = {1.0f, 1.0f, 1.0f})
    {
        decal_proxy proxy{};
        proxy.settings.size = size;
        rendering_engine::place_decal(math::translate(position), proxy);
        return proxy;
    }

    // A camera at the origin looking along +X (the engine's forward), and
    // the cluster grid it sees.
    struct test_view
    {
        math::mat4 view{};
        math::mat4 projection{};
        rendering_engine::gpu_light_cluster_params params{};
    };

    test_view make_view()
    {
        test_view result{};
        result.view = math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::world_up);
        result.projection = math::perspective_reversed(math::half_pi, 16.0f / 9.0f, 0.1f, 200.0f);
        result.params = rendering_engine::make_light_cluster_params(result.view, result.projection, 0, 1);
        return result;
    }

    // The cluster holding the world position @p world in @p view.
    uint32_t cluster_of(const test_view& view, const math::vec3& world)
    {
        const math::vec4 in_view = view.view * math::vec4{world.x, world.y, world.z, 1.0f};
        const rendering_engine::light_cluster_depth depth = rendering_engine::make_light_cluster_depth(view.projection);
        return rendering_engine::light_cluster_index(
            view.projection, depth, math::vec3{in_view.x, in_view.y, in_view.z});
    }

    std::vector<frame_decal> frame_decals(const std::vector<decal_proxy>& proxies)
    {
        std::vector<frame_decal> decals;
        for (size_t index = 0; index < proxies.size(); ++index)
        {
            frame_decal decal{};
            decal.proxy = &proxies[index];
            decal.order = static_cast<uint32_t>(index);
            decals.push_back(decal);
        }
        return decals;
    }
} // namespace

TEST_CASE("decals: a decal's box is its size placed by its node")
{
    decal_proxy proxy{};
    proxy.settings.size = {0.5f, 2.0f, 4.0f};
    rendering_engine::place_decal(math::translate(math::vec3{10.0f, 0.0f, 1.0f}), proxy);
    const math::aabb bounds = rendering_engine::decal_world_bounds(proxy);
    CHECK(bounds.min.x == doctest::Approx(9.75f));
    CHECK(bounds.max.x == doctest::Approx(10.25f));
    CHECK(bounds.min.y == doctest::Approx(-1.0f));
    CHECK(bounds.max.y == doctest::Approx(1.0f));
    CHECK(bounds.min.z == doctest::Approx(-1.0f));
    CHECK(bounds.max.z == doctest::Approx(3.0f));

    // A collapsed extent keeps a sliver of a box, so its inverse exists.
    proxy.settings.size = {0.0f, 1.0f, 1.0f};
    rendering_engine::place_decal(math::mat4{}, proxy);
    const math::aabb flat = rendering_engine::decal_world_bounds(proxy);
    CHECK(flat.max.x - flat.min.x == doctest::Approx(rendering_engine::decal_settings::min_size));
}

TEST_CASE("decals: the packed record maps the world into the unit box")
{
    decal_proxy proxy{};
    proxy.settings.size = {1.0f, 2.0f, 4.0f};
    proxy.settings.color = {1.0f, 0.5f, 0.25f, 0.5f};
    rendering_engine::place_decal(
        math::translate(math::vec3{5.0f, 1.0f, 2.0f}) * math::rotate(math::half_pi, math::world_up), proxy);
    frame_decal decal{};
    decal.proxy = &proxy;
    decal.layer = 3;
    decal.maps = rendering_engine::decal_map_albedo | rendering_engine::decal_map_normal;
    const rendering_engine::gpu_decal packed = rendering_engine::pack_decal({&decal, 0.5f});

    const auto to_box = [&packed](const math::vec3& world)
    {
        math::vec3 box{};
        float* out[3] = {&box.x, &box.y, &box.z};
        for (int row = 0; row < 3; ++row)
        {
            const float* r = packed.world_to_box[row];
            *out[row] = r[0] * world.x + r[1] * world.y + r[2] * world.z + r[3];
        }
        return box;
    };
    const math::vec3 centre = to_box(math::vec3{5.0f, 1.0f, 2.0f});
    CHECK(centre.x == doctest::Approx(0.0f));
    CHECK(centre.y == doctest::Approx(0.0f));
    CHECK(centre.z == doctest::Approx(0.0f));
    // Turned a quarter about the up axis, the decal's forward is +Y: its
    // box's front face is half its depth along it.
    const math::vec3 front = to_box(math::vec3{5.0f, 1.5f, 2.0f});
    CHECK(front.x == doctest::Approx(0.5f));
    const math::vec3 top = to_box(math::vec3{5.0f, 1.0f, 4.0f});
    CHECK(top.z == doctest::Approx(0.5f));

    CHECK(packed.axes[0][1] == doctest::Approx(0.5f));
    CHECK(packed.centre[3] == doctest::Approx(0.25f));
    CHECK(packed.info[0] == 3u);
    CHECK(packed.info[1] == (rendering_engine::decal_map_albedo | rendering_engine::decal_map_normal));
}

TEST_CASE("decals: a decal is binned into the clusters its box reaches")
{
    const test_view view = make_view();
    const decal_proxy proxy = decal_at(math::vec3{10.0f, 0.0f, 0.0f});
    frame_decal decal{};
    decal.proxy = &proxy;
    const rendering_engine::gpu_decal packed = rendering_engine::pack_decal({&decal, 1.0f});

    // The cluster around its centre and the clusters of its corners list it.
    CHECK(rendering_engine::decal_meets_cluster(view.params, cluster_of(view, math::vec3{10.0f, 0.0f, 0.0f}), packed));
    CHECK(rendering_engine::decal_meets_cluster(view.params, cluster_of(view, math::vec3{10.4f, 0.4f, 0.4f}), packed));
    CHECK(rendering_engine::decal_meets_cluster(view.params, cluster_of(view, math::vec3{9.6f, -0.4f, -0.4f}), packed));

    // Clusters well to the side, nearer or farther do not.
    CHECK_FALSE(
        rendering_engine::decal_meets_cluster(view.params, cluster_of(view, math::vec3{10.0f, 8.0f, 0.0f}), packed));
    CHECK_FALSE(
        rendering_engine::decal_meets_cluster(view.params, cluster_of(view, math::vec3{2.0f, 0.0f, 0.0f}), packed));
    CHECK_FALSE(
        rendering_engine::decal_meets_cluster(view.params, cluster_of(view, math::vec3{60.0f, 0.0f, 0.0f}), packed));

    // Only a few of the grid's clusters list a decal a metre wide.
    uint32_t listed = 0;
    for (uint32_t cluster = 0; cluster < rendering_engine::light_cluster_count; ++cluster)
    {
        listed += rendering_engine::decal_meets_cluster(view.params, cluster, packed) ? 1u : 0u;
    }
    CHECK(listed > 0u);
    CHECK(listed < 64u);
}

TEST_CASE("decals: overlapping decals share a cluster in blend order, up to its capacity")
{
    const test_view view = make_view();
    const std::vector<decal_proxy> proxies = {decal_at(math::vec3{10.0f, 0.0f, 0.0f}),
                                              decal_at(math::vec3{10.2f, 0.1f, 0.0f}),
                                              decal_at(math::vec3{10.0f, 9.0f, 0.0f})};
    const std::vector<frame_decal> decals = frame_decals(proxies);
    std::vector<rendering_engine::gpu_decal> packed;
    for (const frame_decal& decal : decals)
    {
        packed.push_back(rendering_engine::pack_decal({&decal, 1.0f}));
    }

    const uint32_t cluster = cluster_of(view, math::vec3{10.1f, 0.05f, 0.0f});
    std::vector<uint32_t> listed;
    rendering_engine::assign_decal_cluster(
        view.params, cluster, packed, rendering_engine::max_decals_per_cluster, listed);
    CHECK(listed == std::vector<uint32_t>{0, 1});

    rendering_engine::assign_decal_cluster(view.params, cluster, packed, 1, listed);
    CHECK(listed == std::vector<uint32_t>{0});
}

TEST_CASE("decals: the cluster grid carries the decal count and the per-cluster capacity in one word")
{
    const uint32_t info = rendering_engine::pack_decal_cluster_info(107, 128);
    CHECK((info & 0xFFFFu) == 107u);
    CHECK((info >> 16) == 128u);
    // The capacity is held to what a cluster lists, the count to 16 bits.
    CHECK((rendering_engine::pack_decal_cluster_info(3, 1000) >> 16) == rendering_engine::max_decals_per_cluster);
    CHECK((rendering_engine::pack_decal_cluster_info(70000, 1) & 0xFFFFu) == 0xFFFFu);
}

TEST_CASE("decals: a view blends its decals by sort order, then creation order")
{
    std::vector<decal_proxy> proxies = {decal_at(math::vec3{5.0f, 0.0f, 0.0f}),
                                        decal_at(math::vec3{6.0f, 0.0f, 0.0f}),
                                        decal_at(math::vec3{7.0f, 0.0f, 0.0f}),
                                        decal_at(math::vec3{8.0f, 0.0f, 0.0f})};
    proxies[0].settings.sort_order = 2;
    proxies[1].settings.sort_order = -1;
    proxies[2].settings.sort_order = 2;
    proxies[3].settings.sort_order = 0;
    const std::vector<frame_decal> decals = frame_decals(proxies);

    view_decals selected;
    rendering_engine::select_view_decals(decals, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    REQUIRE(selected.decals.size() == 4);
    CHECK(selected.decals[0].decal->order == 1);
    CHECK(selected.decals[1].decal->order == 3);
    CHECK(selected.decals[2].decal->order == 0);
    CHECK(selected.decals[3].decal->order == 2);

    // Past the budget the farthest go, and the rest keep their blend order.
    rendering_engine::select_view_decals(decals, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 2, selected);
    REQUIRE(selected.decals.size() == 2);
    CHECK(selected.dropped == 2u);
    CHECK(selected.decals[0].decal->order == 1);
    CHECK(selected.decals[1].decal->order == 0);
}

TEST_CASE("decals: a view culls the decals outside its frustum")
{
    const test_view view = make_view();
    const std::vector<decal_proxy> proxies = {decal_at(math::vec3{10.0f, 0.0f, 0.0f}),
                                              decal_at(math::vec3{-10.0f, 0.0f, 0.0f})};
    const std::vector<frame_decal> decals = frame_decals(proxies);
    const math::frustum frustum = math::frustum::from_view_projection(view.projection * view.view);

    view_decals selected;
    rendering_engine::select_view_decals(decals, &frustum, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    REQUIRE(selected.decals.size() == 1);
    CHECK(selected.decals[0].decal->order == 0);
    CHECK(selected.culled == 1u);
}

TEST_CASE("decals: the distance fade thins a decal out and then drops it")
{
    CHECK(rendering_engine::decal_distance_fade(100.0f, 0.0f, 0.0f) == 1.0f);
    CHECK(rendering_engine::decal_distance_fade(5.0f, 10.0f, 20.0f) == 1.0f);
    CHECK(rendering_engine::decal_distance_fade(15.0f, 10.0f, 20.0f) == doctest::Approx(0.5f));
    CHECK(rendering_engine::decal_distance_fade(25.0f, 10.0f, 20.0f) == 0.0f);
    // A start at or past the end is a step at the end.
    CHECK(rendering_engine::decal_distance_fade(19.0f, 20.0f, 20.0f) == 1.0f);
    CHECK(rendering_engine::decal_distance_fade(21.0f, 20.0f, 20.0f) == 0.0f);

    std::vector<decal_proxy> proxies = {decal_at(math::vec3{15.0f, 0.0f, 0.0f}),
                                        decal_at(math::vec3{30.0f, 0.0f, 0.0f})};
    for (decal_proxy& proxy : proxies)
    {
        proxy.settings.fade_distance_start = 10.0f;
        proxy.settings.fade_distance_end = 20.0f;
    }
    const std::vector<frame_decal> decals = frame_decals(proxies);
    view_decals selected;
    rendering_engine::select_view_decals(decals, nullptr, math::vec3{0.0f, 0.0f, 0.0f}, 16, selected);
    REQUIRE(selected.decals.size() == 1);
    CHECK(selected.decals[0].fade == doctest::Approx(0.5f));
    CHECK(selected.culled == 1u);

    frame_decal decal = decals[0];
    const rendering_engine::gpu_decal packed = rendering_engine::pack_decal({&decal, selected.decals[0].fade});
    CHECK(packed.centre[3] == doctest::Approx(0.5f));
}

TEST_CASE("decals: the angle fade covers facing surfaces and fades the turned ones")
{
    const rendering_engine::decal_angle_cosines cosines = rendering_engine::make_decal_angle_cosines(60.0f, 80.0f);
    CHECK(cosines.start == doctest::Approx(0.5f));
    CHECK(rendering_engine::decal_angle_fade(1.0f, cosines) == 1.0f);
    CHECK(rendering_engine::decal_angle_fade(0.5f, cosines) == doctest::Approx(1.0f));
    const float mid = std::cos(70.0f * math::pi / 180.0f);
    CHECK(rendering_engine::decal_angle_fade(mid, cosines) > 0.4f);
    CHECK(rendering_engine::decal_angle_fade(mid, cosines) < 0.6f);
    CHECK(rendering_engine::decal_angle_fade(0.0f, cosines) == 0.0f);
    CHECK(rendering_engine::decal_angle_fade(-1.0f, cosines) == 0.0f);

    // Equal angles cut at the angle, and angles past 180 degrees clamp.
    const rendering_engine::decal_angle_cosines step = rendering_engine::make_decal_angle_cosines(90.0f, 90.0f);
    CHECK(rendering_engine::decal_angle_fade(0.1f, step) == 1.0f);
    CHECK(rendering_engine::decal_angle_fade(-0.1f, step) == 0.0f);
    const rendering_engine::decal_angle_cosines all = rendering_engine::make_decal_angle_cosines(180.0f, 400.0f);
    CHECK(rendering_engine::decal_angle_fade(-1.0f, all) == 1.0f);
}

TEST_CASE("decals: the render world draws its active, enabled decals in creation order")
{
    rendering_engine::render_world world;
    const rendering_engine::decal_proxy_handle first = world.create_decal(decal_at(math::vec3{1.0f, 0.0f, 0.0f}));
    const rendering_engine::decal_proxy_handle second = world.create_decal(decal_at(math::vec3{2.0f, 0.0f, 0.0f}));
    const rendering_engine::decal_proxy_handle third = world.create_decal(decal_at(math::vec3{3.0f, 0.0f, 0.0f}));

    std::vector<const decal_proxy*> drawn;
    world.collect_drawn_decals(drawn);
    REQUIRE(drawn.size() == 3);

    world.decal(second)->active = false;
    world.decal(third)->settings.enabled = false;
    world.collect_drawn_decals(drawn);
    REQUIRE(drawn.size() == 1);
    CHECK(drawn[0] == world.decal(first));

    world.destroy_decal(first);
    CHECK(world.decal(first) == nullptr);
    CHECK(world.decals().size() == 2);
    world.destroy_decal(second);
    world.destroy_decal(third);
    CHECK(world.decals().empty());
}

TEST_CASE("decals: the atlas gives each set of maps a layer and draws it again when a map changes")
{
    rendering_engine::decal_atlas_layers layers;
    const int albedo = 0;
    const int normal = 0;
    const rendering_engine::decal_atlas_key first{{&albedo, nullptr, nullptr}};
    const rendering_engine::decal_atlas_key second{{&albedo, &normal, nullptr}};
    std::vector<uint32_t> dirty;

    CHECK(layers.acquire(first, {1, 0, 0}, 1) == 0u);
    CHECK(layers.acquire(second, {1, 4, 0}, 1) == 1u);
    // The same set shares its layer.
    CHECK(layers.acquire(first, {1, 0, 0}, 1) == 0u);
    CHECK(layers.layer_count() == 2u);
    layers.take_dirty(dirty);
    CHECK(dirty == std::vector<uint32_t>{0, 1});
    layers.take_dirty(dirty);
    CHECK(dirty.empty());

    // A map that reports another version is drawn again.
    CHECK(layers.acquire(second, {1, 5, 0}, 2) == 1u);
    layers.take_dirty(dirty);
    CHECK(dirty == std::vector<uint32_t>{1});

    // An idle layer is freed and its number given to the next new set.
    std::vector<uint32_t> freed;
    layers.retire(1 + rendering_engine::decal_atlas::idle_frames, rendering_engine::decal_atlas::idle_frames, freed);
    CHECK(freed.empty());
    layers.acquire(second, {1, 5, 0}, 200);
    layers.retire(200, 10, freed);
    CHECK(freed == std::vector<uint32_t>{0});
    CHECK(layers.live_count() == 1u);
    CHECK(layers.layer_count() == 2u);
    const rendering_engine::decal_atlas_key third{{nullptr, &normal, nullptr}};
    CHECK(layers.acquire(third, {0, 5, 0}, 201) == 0u);
    CHECK(layers.key(0) == third);

    // A new atlas draws every live layer.
    layers.take_dirty(dirty);
    layers.mark_all_dirty();
    layers.take_dirty(dirty);
    CHECK(dirty == std::vector<uint32_t>{0, 1});

    // The trailing free layers drop off the count.
    layers.retire(1000, 10, freed);
    CHECK(layers.layer_count() == 0u);
}
