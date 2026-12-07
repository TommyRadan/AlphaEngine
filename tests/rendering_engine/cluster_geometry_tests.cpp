// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <bit>
#include <cstdint>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <rendering_engine/resources/mesh_arena.hpp>

namespace
{
    using rendering_engine::pack_cluster_geometry;

    assets::mesh_cluster run(uint32_t first_index, uint32_t index_count)
    {
        assets::mesh_cluster cluster;
        cluster.first_index = first_index;
        cluster.index_count = index_count;
        return cluster;
    }
} // namespace

TEST_CASE("cluster geometry: a cluster's vertices come in first-use order and its triangles name them")
{
    // Two triangles of a quad after a triangle the cluster leaves out.
    const std::vector<uint32_t> indices{9, 9, 9, 4, 7, 5, 5, 7, 6};
    const std::vector<uint32_t> packed = pack_cluster_geometry(indices, run(3, 6));
    REQUIRE(packed.size() == 1 + 4 + 2);
    CHECK(packed[0] == 4);
    CHECK(packed[1] == 4);
    CHECK(packed[2] == 7);
    CHECK(packed[3] == 5);
    CHECK(packed[4] == 6);
    CHECK(packed[5] == (0u | (1u << 8) | (2u << 16)));
    CHECK(packed[6] == (2u | (1u << 8) | (3u << 16)));
}

TEST_CASE("cluster geometry: a cluster a mesh shader cannot draw has none")
{
    const std::vector<uint32_t> indices{0, 1, 2};
    CHECK(pack_cluster_geometry(indices, run(3, 3)).empty());
    CHECK(pack_cluster_geometry(indices, run(0, 2)).empty());

    // More triangles than a mesh workgroup writes.
    std::vector<uint32_t> many((rendering_engine::max_cluster_triangles + 1) * 3, 0u);
    CHECK(pack_cluster_geometry(many, run(0, static_cast<uint32_t>(many.size()))).empty());

    // More vertices than a mesh workgroup writes.
    std::vector<uint32_t> spread;
    for (uint32_t i = 0; i < 70 * 3; ++i)
    {
        spread.push_back(i);
    }
    CHECK(pack_cluster_geometry(spread, run(0, 70 * 3)).empty());
}

TEST_CASE("cluster geometry: every cluster the cook builds fits a mesh shader")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    REQUIRE(assets::build_clusters(mesh) > 0);
    for (const assets::mesh_cluster& cluster : mesh.clusters)
    {
        const std::vector<uint32_t> packed = pack_cluster_geometry(mesh.indices, cluster);
        REQUIRE_FALSE(packed.empty());
        const uint32_t vertices = packed[0];
        REQUIRE(packed.size() == 1 + vertices + cluster.index_count / 3);
        // Each triangle's corners name the indices of the run.
        for (uint32_t t = 0; t < cluster.index_count / 3; ++t)
        {
            const uint32_t corners = packed[1 + vertices + t];
            for (uint32_t c = 0; c < 3; ++c)
            {
                const uint32_t local = (corners >> (8 * c)) & 0xffu;
                REQUIRE(local < vertices);
                CHECK(packed[1 + local] == mesh.indices[cluster.first_index + t * 3 + c]);
            }
        }
    }
    const rendering_engine::gpu_cluster record = rendering_engine::pack_cluster(mesh.clusters.front(), 123);
    CHECK(std::bit_cast<uint32_t>(record.cone_axis.w) == 123u);
    CHECK(std::bit_cast<uint32_t>(rendering_engine::pack_cluster(mesh.clusters.front()).cone_axis.w) ==
          rendering_engine::no_cluster_geometry);
}
