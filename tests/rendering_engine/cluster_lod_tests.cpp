// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include <assets/cluster_hierarchy.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/vertex.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/passes/cluster_lod.hpp>

namespace
{
    using position = std::array<float, 3>;

    position position_of(const assets::mesh_data& mesh, uint32_t vertex)
    {
        position p{};
        std::memcpy(p.data(), mesh.vertex_bytes.data() + std::size_t{vertex} * mesh.vertex_stride, sizeof(p));
        return p;
    }

    // A unit UV sphere welded into a closed surface, with its clusters and
    // their hierarchy, as the cook builds them.
    assets::mesh_data sphere_with_hierarchy()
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
        assets::mesh_data mesh = assets::mesh_data::from_vertices(vertices, std::move(indices));
        assets::optimize_mesh(mesh);
        assets::build_clusters(mesh);
        assets::build_cluster_hierarchy(mesh);
        return mesh;
    }

    struct cut
    {
        std::size_t triangles{0};
        bool closed{false};
    };

    // The clusters @p view draws of @p mesh placed by @p world: their
    // triangles, and whether every edge is shared by exactly two of them.
    cut draw(const assets::mesh_data& mesh,
             const rendering_engine::cluster_lod_view& view,
             const core::math::mat4& world,
             float world_scale)
    {
        cut result;
        std::map<std::pair<position, position>, int> edges;
        for (const assets::mesh_cluster& cluster : mesh.cluster_hierarchy)
        {
            if (!rendering_engine::cluster_level_selected(view, world, world_scale, cluster))
            {
                continue;
            }
            result.triangles += cluster.index_count / 3;
            for (uint32_t t = 0; t < cluster.index_count; t += 3)
            {
                for (uint32_t c = 0; c < 3; ++c)
                {
                    position a = position_of(mesh, mesh.indices[cluster.first_index + t + c]);
                    position b = position_of(mesh, mesh.indices[cluster.first_index + t + (c + 1) % 3]);
                    if (b < a)
                    {
                        std::swap(a, b);
                    }
                    ++edges[{a, b}];
                }
            }
        }
        result.closed = !edges.empty();
        for (const auto& [edge, count] : edges)
        {
            result.closed = result.closed && count == 2;
        }
        return result;
    }
} // namespace

TEST_CASE("cluster lod: a view draws one closed surface whose triangles fall with distance")
{
    const assets::mesh_data mesh = sphere_with_hierarchy();
    REQUIRE(mesh.cluster_hierarchy.size() > mesh.clusters.size());
    std::size_t full = 0;
    for (const assets::mesh_cluster& cluster : mesh.clusters)
    {
        full += cluster.index_count / 3;
    }

    // A 1080-pixel-high view with a 60-degree field of view, a pixel of error.
    rendering_engine::cluster_lod_view view;
    view.scale = 1080.0f * 0.5f / std::tan(0.5f * 1.0471976f);
    view.threshold = 1.0f;
    const core::math::mat4 world{1.0f};

    std::size_t previous = full + 1;
    for (const float distance : {1.5f, 4.0f, 16.0f, 64.0f, 256.0f, 1024.0f})
    {
        CAPTURE(distance);
        view.eye = core::math::vec3{0.0f, 0.0f, distance};
        const cut drawn = draw(mesh, view, world, 1.0f);
        CHECK(drawn.closed);
        CHECK(drawn.triangles <= previous);
        previous = drawn.triangles;
    }
    // Far away the sphere is drawn with a small fraction of its triangles.
    CHECK(previous < full / 8);

    // Scaling the placement up by four draws what a view four times nearer
    // to the unscaled mesh draws.
    view.eye = core::math::vec3{0.0f, 0.0f, 64.0f};
    core::math::mat4 scaled{4.0f};
    scaled.m[15] = 1.0f;
    const cut near_scaled = draw(mesh, view, scaled, 4.0f);
    view.eye = core::math::vec3{0.0f, 0.0f, 16.0f};
    CHECK(near_scaled.triangles == draw(mesh, view, world, 1.0f).triangles);
}

TEST_CASE("cluster lod: without a scale a view draws the full level")
{
    const assets::mesh_data mesh = sphere_with_hierarchy();
    rendering_engine::cluster_lod_view view;
    view.scale = 0.0f;
    const core::math::mat4 world{1.0f};
    std::size_t full = 0;
    for (const assets::mesh_cluster& cluster : mesh.clusters)
    {
        full += cluster.index_count / 3;
    }
    const cut drawn = draw(mesh, view, world, 1.0f);
    CHECK(drawn.closed);
    CHECK(drawn.triangles <= full);

    // An orthographic view picks by the scale alone, wherever the eye is.
    view.scale = -0.5f;
    view.eye = core::math::vec3{0.0f, 0.0f, 1000.0f};
    const cut coarse = draw(mesh, view, world, 1.0f);
    CHECK(coarse.closed);
    CHECK(coarse.triangles < full);
}

TEST_CASE("cluster lod: the cut rule draws a coarser cluster in place of an absent finer group")
{
    // Own error 4 pixels, parent's 9, threshold 2: too coarse while its finer
    // group is held, drawn in its place while that group is absent.
    CHECK_FALSE(rendering_engine::cluster_cut_selected(4.0f, 9.0f, 2.0f));
    CHECK(rendering_engine::cluster_cut_selected(
        4.0f, 9.0f, 2.0f, rendering_engine::cluster_residency{.present = true, .source_absent = true}));
    // A cluster whose own group is absent is never drawn.
    CHECK_FALSE(rendering_engine::cluster_cut_selected(
        1.0f, 9.0f, 2.0f, rendering_engine::cluster_residency{.present = false}));
    // A finer parent than the threshold leaves the cluster to its parent.
    CHECK_FALSE(rendering_engine::cluster_cut_selected(
        1.0f, 2.0f, 2.0f, rendering_engine::cluster_residency{.present = true, .source_absent = true}));
    CHECK(rendering_engine::cluster_cut_selected(1.0f, 2.5f, 2.0f));
}
