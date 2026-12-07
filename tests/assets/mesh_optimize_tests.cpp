// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>

namespace
{
    using triangle = std::array<float, 9>;

    // The mesh's triangles by their corner positions, each rotated to start
    // at its smallest corner, so two meshes that draw the same triangles
    // compare equal whatever their vertex and index order.
    std::multiset<triangle> triangles_of(const assets::mesh_data& mesh, std::size_t first, std::size_t count)
    {
        std::multiset<triangle> result;
        for (std::size_t i = first; i < first + count; i += 3)
        {
            std::array<std::array<float, 3>, 3> corners{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                std::memcpy(corners[c].data(),
                            mesh.vertex_bytes.data() + std::size_t{mesh.indices[i + c]} * mesh.vertex_stride,
                            sizeof(float) * 3);
            }
            const auto smallest = std::min_element(corners.begin(), corners.end()) - corners.begin();
            triangle t{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                const auto& corner = corners[(static_cast<std::size_t>(smallest) + c) % 3];
                std::copy(corner.begin(), corner.end(), t.begin() + static_cast<std::ptrdiff_t>(c * 3));
            }
            result.insert(t);
        }
        return result;
    }
} // namespace

TEST_CASE("mesh optimize: optimising reorders a mesh without changing the triangles it draws")
{
    const assets::mesh_data original = assets::mesh_generators::generate(assets::mesh_generators::sphere{16, 32});
    assets::mesh_data optimized = original;
    REQUIRE(assets::optimize_mesh(optimized));
    CHECK(optimized.indices.size() == original.indices.size());
    CHECK(optimized.vertex_bytes.size() <= original.vertex_bytes.size());
    CHECK(triangles_of(optimized, 0, optimized.indices.size()) == triangles_of(original, 0, original.indices.size()));
}

TEST_CASE("mesh optimize: levels of detail shrink, grow in error and share the mesh's vertices")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::torus{1.0f, 0.4f, 32, 128});
    const std::size_t full = mesh.indices.size();
    const std::size_t vertices = mesh.vertex_bytes.size() / mesh.vertex_stride;
    const uint32_t levels = assets::generate_lods(mesh);
    REQUIRE(levels >= 3);
    REQUIRE(mesh.lods.size() == levels);
    CHECK(mesh.lods[0].first_index == 0);
    CHECK(mesh.lods[0].index_count == full);
    CHECK(mesh.lods[0].error == 0.0f);
    for (std::size_t level = 1; level < mesh.lods.size(); ++level)
    {
        const assets::mesh_lod& lod = mesh.lods[level];
        CHECK(lod.index_count % 3 == 0);
        CHECK(lod.index_count < mesh.lods[level - 1].index_count);
        CHECK(lod.error >= mesh.lods[level - 1].error);
        CHECK(lod.first_index == mesh.lods[level - 1].first_index + mesh.lods[level - 1].index_count);
    }
    CHECK(mesh.indices.size() == mesh.lods.back().first_index + mesh.lods.back().index_count);
    CHECK(std::all_of(mesh.indices.begin(), mesh.indices.end(), [&](uint32_t i) { return i < vertices; }));

    // Already levelled geometry is left as it is.
    const std::vector<uint32_t> before = mesh.indices;
    CHECK(assets::generate_lods(mesh) == levels);
    CHECK_FALSE(assets::optimize_mesh(mesh));
    CHECK(mesh.indices == before);
}

TEST_CASE("mesh optimize: geometry without indices, or too small to simplify, keeps one level")
{
    assets::mesh_data unindexed = assets::mesh_generators::generate(assets::mesh_generators::box{});
    unindexed.indices.clear();
    CHECK_FALSE(assets::optimize_mesh(unindexed));
    CHECK(assets::generate_lods(unindexed) == 1);
    CHECK(unindexed.lods.empty());

    assets::mesh_data quad = assets::mesh_generators::generate(assets::mesh_generators::plane{});
    CHECK(assets::generate_lods(quad) == 1);
    CHECK(quad.lods.empty());
}

TEST_CASE("mesh optimize: clusters tile the full level and bound their triangles")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    REQUIRE(assets::optimize_mesh(mesh));
    REQUIRE(assets::generate_lods(mesh) > 1);
    const assets::mesh_data before = mesh;
    const uint32_t full = mesh.lods.front().index_count;

    const assets::cluster_options options{};
    const uint32_t count = assets::build_clusters(mesh, options);
    REQUIRE(count > 1);
    REQUIRE(mesh.clusters.size() == count);
    CHECK(mesh.indices.size() == before.indices.size());
    CHECK(mesh.lods.size() == before.lods.size());
    // The full level draws the same triangles, the coarser levels the same indices.
    CHECK(triangles_of(mesh, 0, full) == triangles_of(before, 0, full));
    CHECK(std::equal(mesh.indices.begin() + full, mesh.indices.end(), before.indices.begin() + full));

    uint32_t next = 0;
    for (const assets::mesh_cluster& cluster : mesh.clusters)
    {
        CHECK(cluster.first_index == next);
        CHECK(cluster.index_count > 0);
        CHECK(cluster.index_count % 3 == 0);
        CHECK(cluster.index_count <= options.max_triangles * 3);
        std::set<uint32_t> vertices;
        for (uint32_t i = cluster.first_index; i < cluster.first_index + cluster.index_count; ++i)
        {
            vertices.insert(mesh.indices[i]);
            float p[3];
            std::memcpy(p, mesh.vertex_bytes.data() + std::size_t{mesh.indices[i]} * mesh.vertex_stride, sizeof(p));
            CHECK(p[0] >= cluster.bounds.min.x);
            CHECK(p[1] >= cluster.bounds.min.y);
            CHECK(p[2] >= cluster.bounds.min.z);
            CHECK(p[0] <= cluster.bounds.max.x);
            CHECK(p[1] <= cluster.bounds.max.y);
            CHECK(p[2] <= cluster.bounds.max.z);
            const float dx = p[0] - cluster.sphere_center.x;
            const float dy = p[1] - cluster.sphere_center.y;
            const float dz = p[2] - cluster.sphere_center.z;
            CHECK(dx * dx + dy * dy + dz * dz <= cluster.sphere_radius * cluster.sphere_radius * 1.0001f + 1.0e-6f);
        }
        CHECK(vertices.size() <= options.max_vertices);
        next += cluster.index_count;
    }
    CHECK(next == full);

    // A sphere's clusters each face one way, so some can be culled as back faces.
    CHECK(std::any_of(mesh.clusters.begin(),
                      mesh.clusters.end(),
                      [](const assets::mesh_cluster& cluster) { return cluster.cone_cutoff < 1.0f; }));
    CHECK(assets::build_clusters(mesh) == 0);
}

TEST_CASE("mesh optimize: small, unindexed and skinned geometry gets no clusters")
{
    assets::mesh_data small = assets::mesh_generators::generate(assets::mesh_generators::sphere{4, 8});
    CHECK(assets::build_clusters(small) == 0);
    CHECK(small.clusters.empty());

    assets::mesh_data unindexed = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    unindexed.indices.clear();
    CHECK(assets::build_clusters(unindexed) == 0);

    assets::mesh_data skinned = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    skinned.format = assets::vertex_format::position_uv_normal_tangent_skin;
    CHECK(assets::build_clusters(skinned) == 0);
}
