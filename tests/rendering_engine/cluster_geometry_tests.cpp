// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <bit>
#include <cstdint>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/passes/cluster_lod.hpp>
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

TEST_CASE("cluster geometry: a patched cluster record reaches the GPU at the flush, and its flags give its residency")
{
    rendering_engine::gpu::backend::null::null_device device;
    rendering_engine::mesh_arena arena{device};
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    assets::optimize_mesh(mesh);
    assets::build_clusters(mesh);
    REQUIRE(mesh.clusters.size() > 2);
    const auto placed = arena.place(mesh.vertex_bytes.data(),
                                    mesh.vertex_bytes.size(),
                                    mesh.vertex_stride,
                                    mesh.indices.data(),
                                    mesh.indices.size(),
                                    mesh.clusters);
    REQUIRE(placed.has_value());
    REQUIRE(placed->clusters.size == mesh.clusters.size());

    // A placed cluster is held, its source too.
    using rendering_engine::cluster_word;
    CHECK(arena.cluster_word_of(*placed, 1, cluster_word::flags) == 0u);
    const auto held = rendering_engine::cluster_residency_of_flags(0u);
    CHECK(held.present);
    CHECK_FALSE(held.source_absent);

    const auto read_word = [&](uint32_t cluster, cluster_word word)
    {
        uint32_t value = 0;
        const std::size_t at = ((placed->clusters.offset + cluster) * (sizeof(rendering_engine::gpu_cluster) / 4) +
                                static_cast<uint32_t>(word)) *
                               sizeof(uint32_t);
        REQUIRE(device.read_buffer(arena.cluster_buffer(), &value, sizeof(value), at));
        return value;
    };

    // A patch changes the CPU copy at once and the GPU's at the flush.
    const uint32_t first_index = arena.cluster_word_of(*placed, 1, cluster_word::first_index);
    CHECK(arena.patch_cluster(*placed, 1, cluster_word::flags, rendering_engine::cluster_absent));
    CHECK(arena.patch_cluster(*placed, 2, cluster_word::flags, rendering_engine::cluster_source_absent));
    CHECK(arena.patch_cluster(*placed, 2, cluster_word::first_index, 12345u));
    CHECK(arena.cluster_word_of(*placed, 1, cluster_word::flags) == rendering_engine::cluster_absent);
    CHECK(read_word(1, cluster_word::flags) == 0u);
    arena.flush_cluster_patches();
    CHECK(read_word(1, cluster_word::flags) == rendering_engine::cluster_absent);
    CHECK(read_word(1, cluster_word::first_index) == first_index);
    CHECK(read_word(2, cluster_word::flags) == rendering_engine::cluster_source_absent);
    CHECK(read_word(2, cluster_word::first_index) == 12345u);

    const auto absent = rendering_engine::cluster_residency_of_flags(rendering_engine::cluster_absent);
    CHECK_FALSE(absent.present);
    const auto standing_in = rendering_engine::cluster_residency_of_flags(rendering_engine::cluster_source_absent);
    CHECK(standing_in.present);
    CHECK(standing_in.source_absent);

    // A cluster past the allocation's is refused.
    CHECK_FALSE(arena.patch_cluster(*placed, static_cast<uint32_t>(mesh.clusters.size()), cluster_word::flags, 1u));
    // clang-tidy 18 takes a member function named free for the C library's free.
    arena.free(*placed); // NOLINT(clang-analyzer-unix.Malloc)
}
