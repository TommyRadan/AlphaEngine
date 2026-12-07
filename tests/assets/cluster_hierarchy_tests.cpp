// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include <assets/cluster_hierarchy.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/vertex.hpp>
#include <core/math/vec3.hpp>

namespace
{
    using position = std::array<float, 3>;

    position position_of(const assets::mesh_data& mesh, uint32_t vertex)
    {
        position p{};
        std::memcpy(p.data(), mesh.vertex_bytes.data() + std::size_t{vertex} * mesh.vertex_stride, sizeof(p));
        return p;
    }

    // A UV sphere welded into a closed surface: its positions alone, each
    // once (the seam and the poles repeat them), without the triangles the
    // poles collapse.
    assets::mesh_data welded_sphere()
    {
        const assets::mesh_data source = assets::mesh_generators::generate(assets::mesh_generators::sphere{64, 128});
        std::map<position, uint32_t> welded;
        std::vector<assets::vertex_position> vertices;
        std::vector<uint32_t> indices;
        for (std::size_t t = 0; t < source.indices.size(); t += 3)
        {
            std::array<uint32_t, 3> corners{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                const position p = position_of(source, source.indices[t + c]);
                // The seam's two columns meet within rounding, not bit for bit.
                const position key{std::round(p[0] * 1.0e4f), std::round(p[1] * 1.0e4f), std::round(p[2] * 1.0e4f)};
                const auto [found, added] = welded.emplace(key, static_cast<uint32_t>(vertices.size()));
                if (added)
                {
                    vertices.push_back(assets::vertex_position{core::math::vec3{p[0], p[1], p[2]}});
                }
                corners[c] = found->second;
            }
            if (corners[0] != corners[1] && corners[1] != corners[2] && corners[0] != corners[2])
            {
                indices.insert(indices.end(), corners.begin(), corners.end());
            }
        }
        return assets::mesh_data::from_vertices(vertices, std::move(indices));
    }

    // The welded sphere's clusters, built the way the cook builds them.
    assets::mesh_data clustered_sphere()
    {
        assets::mesh_data mesh = welded_sphere();
        assets::optimize_mesh(mesh);
        assets::build_clusters(mesh);
        return mesh;
    }

    // The clusters a renderer draws at object-space error @p threshold:
    // those whose own error is within it and whose parent's is not.
    std::vector<const assets::mesh_cluster*> cut(const assets::mesh_data& mesh, float threshold)
    {
        std::vector<const assets::mesh_cluster*> drawn;
        for (const assets::mesh_cluster& cluster : mesh.cluster_hierarchy)
        {
            if (cluster.lod_error <= threshold && cluster.parent_error > threshold)
            {
                drawn.push_back(&cluster);
            }
        }
        return drawn;
    }

    // Whether every edge of @p drawn's triangles is shared by exactly two
    // triangles: the drawn surface is closed, with no crack between clusters
    // of different levels.
    bool closed(const assets::mesh_data& mesh, const std::vector<const assets::mesh_cluster*>& drawn)
    {
        std::map<std::pair<position, position>, int> edges;
        for (const assets::mesh_cluster* cluster : drawn)
        {
            for (uint32_t t = 0; t < cluster->index_count; t += 3)
            {
                std::array<position, 3> corners{};
                for (uint32_t c = 0; c < 3; ++c)
                {
                    corners[c] = position_of(mesh, mesh.indices[cluster->first_index + t + c]);
                }
                for (uint32_t c = 0; c < 3; ++c)
                {
                    position a = corners[c];
                    position b = corners[(c + 1) % 3];
                    if (b < a)
                    {
                        std::swap(a, b);
                    }
                    if (a != b)
                    {
                        ++edges[{a, b}];
                    }
                }
            }
        }
        for (const auto& [edge, count] : edges)
        {
            if (count != 2)
            {
                return false;
            }
        }
        return !edges.empty();
    }

    std::size_t triangles_of(const std::vector<const assets::mesh_cluster*>& drawn)
    {
        std::size_t triangles = 0;
        for (const assets::mesh_cluster* cluster : drawn)
        {
            triangles += cluster->index_count / 3;
        }
        return triangles;
    }
} // namespace

TEST_CASE("cluster hierarchy: errors grow and spheres nest from the full level up to the roots")
{
    assets::mesh_data mesh = clustered_sphere();
    const std::size_t full_level = mesh.clusters.size();
    const std::size_t indices_before = mesh.indices.size();
    REQUIRE(assets::build_cluster_hierarchy(mesh) > full_level);
    REQUIRE(mesh.cluster_hierarchy.size() > full_level);
    CHECK(mesh.indices.size() > indices_before);

    std::size_t roots = 0;
    for (std::size_t i = 0; i < mesh.cluster_hierarchy.size(); ++i)
    {
        const assets::mesh_cluster& cluster = mesh.cluster_hierarchy[i];
        CHECK(static_cast<std::size_t>(cluster.first_index) + cluster.index_count <= mesh.indices.size());
        CHECK(cluster.index_count % 3 == 0);
        CHECK(cluster.index_count <= 124 * 3);
        std::set<uint32_t> vertices(mesh.indices.begin() + cluster.first_index,
                                    mesh.indices.begin() + cluster.first_index + cluster.index_count);
        CHECK(vertices.size() <= 64);
        CHECK(cluster.lod_error <= cluster.parent_error);
        if (i < full_level)
        {
            // The full level keeps its own runs, with the parents the
            // hierarchy gave them.
            CHECK(cluster.first_index == mesh.clusters[i].first_index);
            CHECK(cluster.lod_error == 0.0f);
            CHECK(cluster.parent_error == mesh.clusters[i].parent_error);
        }
        if (cluster.parent_error == std::numeric_limits<float>::max())
        {
            ++roots;
            continue;
        }
        const float dx = cluster.lod_center.x - cluster.parent_center.x;
        const float dy = cluster.lod_center.y - cluster.parent_center.y;
        const float dz = cluster.lod_center.z - cluster.parent_center.z;
        CHECK(std::sqrt(dx * dx + dy * dy + dz * dz) + cluster.lod_radius <= cluster.parent_radius * 1.0001f + 1.0e-5f);
    }
    CHECK(roots > 0);
    CHECK(roots < full_level);
    CHECK(assets::build_cluster_hierarchy(mesh) == 0);
}

TEST_CASE("cluster hierarchy: every cut draws a closed surface, coarser as the threshold grows")
{
    assets::mesh_data mesh = clustered_sphere();
    REQUIRE(assets::build_cluster_hierarchy(mesh) > 0);

    const std::vector<const assets::mesh_cluster*> finest = cut(mesh, 0.0f);
    CHECK(finest.size() == mesh.clusters.size());
    CHECK(closed(mesh, finest));

    float largest = 0.0f;
    for (const assets::mesh_cluster& cluster : mesh.cluster_hierarchy)
    {
        largest = std::max(largest, cluster.lod_error);
    }
    REQUIRE(largest > 0.0f);
    std::size_t previous = triangles_of(finest);
    for (const float fraction : {0.01f, 0.05f, 0.2f, 0.5f, 1.0f})
    {
        CAPTURE(fraction);
        const std::vector<const assets::mesh_cluster*> drawn = cut(mesh, largest * fraction);
        CHECK(closed(mesh, drawn));
        const std::size_t triangles = triangles_of(drawn);
        CHECK(triangles <= previous);
        previous = triangles;
    }
    CHECK(previous < triangles_of(finest) / 4);
}

TEST_CASE("cluster hierarchy: geometry with few or no clusters gets none")
{
    assets::mesh_data small = assets::mesh_generators::generate(assets::mesh_generators::sphere{16, 32});
    assets::build_clusters(small);
    CHECK(assets::build_cluster_hierarchy(small) == 0);
    CHECK(small.cluster_hierarchy.empty());

    assets::mesh_data unclustered = assets::mesh_generators::generate(assets::mesh_generators::sphere{64, 128});
    CHECK(assets::build_cluster_hierarchy(unclustered) == 0);
}
