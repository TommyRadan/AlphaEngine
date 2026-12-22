// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/lighting/light_clusters.hpp>

using rendering_engine::light_cluster_depth;
namespace math = core::math;

namespace
{
    math::mat4 test_projection()
    {
        return math::perspective_reversed(math::half_pi, 16.0f / 9.0f, 0.1f, 200.0f);
    }
} // namespace

TEST_CASE("light clusters: a perspective projection slices exponentially between its planes")
{
    const light_cluster_depth depth = rendering_engine::make_light_cluster_depth(test_projection());
    CHECK_FALSE(depth.linear);
    CHECK(depth.near_depth == doctest::Approx(0.1f).epsilon(1e-4));
    CHECK(depth.far_depth == doctest::Approx(200.0f).epsilon(1e-3));
    CHECK(rendering_engine::light_cluster_slice_depth(depth, 0) == doctest::Approx(0.1f).epsilon(1e-4));
    CHECK(rendering_engine::light_cluster_slice_depth(depth, rendering_engine::light_cluster_slices) ==
          doctest::Approx(200.0f).epsilon(1e-3));

    // Each slice spans the same depth ratio, and a depth inside a slice
    // maps back to it.
    for (uint32_t slice = 0; slice < rendering_engine::light_cluster_slices; ++slice)
    {
        const float begin = rendering_engine::light_cluster_slice_depth(depth, slice);
        const float end = rendering_engine::light_cluster_slice_depth(depth, slice + 1);
        CHECK(end > begin);
        CHECK(rendering_engine::light_cluster_slice(depth, (begin + end) * 0.5f) == slice);
    }
    CHECK(rendering_engine::light_cluster_slice(depth, 0.001f) == 0);
    CHECK(rendering_engine::light_cluster_slice(depth, 1e6f) == rendering_engine::light_cluster_slices - 1);
}

TEST_CASE("light clusters: a far plane past the slices' reach leaves them where they are and the last one open")
{
    namespace re = rendering_engine;
    const math::mat4 at_reach =
        math::perspective_reversed(math::half_pi, 16.0f / 9.0f, 0.1f, re::light_cluster_slice_reach);
    const light_cluster_depth expected = re::make_light_cluster_depth(at_reach);
    for (const math::mat4& projection : {math::perspective_reversed(math::half_pi, 16.0f / 9.0f, 0.1f, 1.0e6f),
                                         math::perspective_reversed_infinite(math::half_pi, 16.0f / 9.0f, 0.1f)})
    {
        const light_cluster_depth depth = re::make_light_cluster_depth(projection);
        CHECK(depth.far_depth > 5.0e5f);
        CHECK(depth.scale == doctest::Approx(expected.scale).epsilon(1e-3));
        CHECK(depth.bias == doctest::Approx(expected.bias).epsilon(1e-3));
        CHECK(re::light_cluster_slice(depth, 5.0e5f) == re::light_cluster_slices - 1);

        // The last slice's box holds everything past its start, and nothing well before it.
        const re::gpu_light_cluster_params params = re::make_light_cluster_params(math::mat4{}, projection, 0, 16);
        const math::vec3 distant{0.0f, 0.0f, -5.0e5f};
        const math::aabb box = re::light_cluster_bounds(params, re::light_cluster_index(projection, depth, distant));
        const float begin = re::light_cluster_slice_depth(depth, re::light_cluster_slices - 1);
        CHECK(box.min.z <= distant.z);
        CHECK(box.max.z >= -begin);
        CHECK(box.max.z < -0.99f * begin);
    }
}

TEST_CASE("light clusters: an orthographic projection from the eye slices linearly")
{
    const light_cluster_depth depth =
        rendering_engine::make_light_cluster_depth(math::ortho_reversed(-5.0f, 5.0f, -5.0f, 5.0f, 0.0f, 48.0f));
    CHECK(depth.linear);
    CHECK(rendering_engine::light_cluster_slice(depth, 1.0f) == 0);
    CHECK(rendering_engine::light_cluster_slice(depth, 47.0f) == rendering_engine::light_cluster_slices - 1);
    CHECK(rendering_engine::light_cluster_slice(depth, 25.0f) == 12);
}

TEST_CASE("light clusters: a view-space point finds the tile it projects into")
{
    const math::mat4 projection = test_projection();
    const light_cluster_depth depth = rendering_engine::make_light_cluster_depth(projection);
    const auto cluster_of = [&](const math::vec3& view_position)
    { return rendering_engine::light_cluster_index(projection, depth, view_position); };
    const auto tile_x = [](uint32_t cluster) { return cluster % rendering_engine::light_cluster_tiles_x; };
    const auto tile_y = [](uint32_t cluster)
    { return (cluster / rendering_engine::light_cluster_tiles_x) % rendering_engine::light_cluster_tiles_y; };

    // On the axis: the middle tiles.
    const uint32_t centre = cluster_of(math::vec3{0.0f, 0.0f, -10.0f});
    CHECK(tile_x(centre) == rendering_engine::light_cluster_tiles_x / 2);
    CHECK(tile_y(centre) == rendering_engine::light_cluster_tiles_y / 2);
    CHECK(centre / (rendering_engine::light_cluster_tiles_x * rendering_engine::light_cluster_tiles_y) ==
          rendering_engine::light_cluster_slice(depth, 10.0f));

    // Far to the left and right, and outside the view: clamped to the
    // edge tiles.
    CHECK(tile_x(cluster_of(math::vec3{-17.0f, 0.0f, -10.0f})) == 0);
    CHECK(tile_x(cluster_of(math::vec3{17.0f, 0.0f, -10.0f})) == rendering_engine::light_cluster_tiles_x - 1);
    CHECK(tile_x(cluster_of(math::vec3{-500.0f, 0.0f, -10.0f})) == 0);
    CHECK(tile_y(cluster_of(math::vec3{0.0f, 9.9f, -10.0f})) == rendering_engine::light_cluster_tiles_y - 1);
    CHECK(tile_y(cluster_of(math::vec3{0.0f, -9.9f, -10.0f})) == 0);
}

TEST_CASE("light clusters: the parameters carry the grid, the slicing and the light count")
{
    const math::mat4 projection = test_projection();
    const math::mat4 view =
        math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f});
    const rendering_engine::gpu_light_cluster_params params =
        rendering_engine::make_light_cluster_params(view, projection, 37, 1000);
    CHECK(params.grid[0] == rendering_engine::light_cluster_tiles_x);
    CHECK(params.grid[1] == rendering_engine::light_cluster_tiles_y);
    CHECK(params.grid[2] == rendering_engine::light_cluster_slices);
    CHECK(params.grid[3] == rendering_engine::max_lights_per_cluster);
    CHECK(params.info[0] == 37);
    CHECK(params.info[1] == 0);
    CHECK(params.depth[0] == doctest::Approx(0.1f).epsilon(1e-4));
}

TEST_CASE("light clusters: the bounds follow the packed order, an unbounded light marked")
{
    rendering_engine::light_proxy spot{};
    spot.type = rendering_engine::light_type::spot;
    spot.position = math::vec3{0.0f, 0.0f, 5.0f};
    spot.direction = math::vec3{0.0f, 0.0f, -1.0f};
    spot.range = 4.0f;
    rendering_engine::light_proxy point{};
    point.type = rendering_engine::light_type::point;
    point.position = math::vec3{1.0f, 2.0f, 3.0f};
    point.range = 2.0f;
    rendering_engine::light_proxy unbounded{};
    unbounded.type = rendering_engine::light_type::point;

    rendering_engine::view_lights lights;
    lights.spot.push_back(&spot);
    lights.point.push_back(&point);
    lights.point.push_back(&unbounded);

    std::vector<math::vec4> bounds;
    rendering_engine::pack_light_cluster_bounds(lights, bounds);
    REQUIRE(bounds.size() == 3);
    CHECK(bounds[0].x == 1.0f);
    CHECK(bounds[0].w == 2.0f);
    CHECK(bounds[1].w < 0.0f);
    CHECK(bounds[2].z < 5.0f);
    CHECK(bounds[2].w > 0.0f);
    CHECK(bounds[2].w <= 4.0f);
}

TEST_CASE("light clusters: the probe blocks follow every cluster's lights and decals in one index list")
{
    namespace re = rendering_engine;
    // Past the lights and the decals of every cluster, each cluster's probe count and its probes.
    CHECK(re::light_cluster_probe_block(0, 16, 4, 8) == re::light_cluster_count * 20u);
    CHECK(re::light_cluster_probe_block(1, 16, 4, 8) == re::light_cluster_count * 20u + 9u);
    // The blocks of neighbouring clusters touch without overlapping, and the last ends the list.
    CHECK(re::light_cluster_probe_block(re::light_cluster_count - 1u, 16, 4, 8) + 9u ==
          re::light_cluster_index_words(16, 4, 8));
    CHECK(re::light_cluster_index_words(16, 4, 8) == std::size_t{re::light_cluster_count} * (16u + 4u + 9u));
}
