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
