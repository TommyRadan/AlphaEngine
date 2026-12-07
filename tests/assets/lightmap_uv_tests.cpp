// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <xatlas.h>

#include <assets/cook.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using corner = std::array<float, 3>;

    corner position_of(const assets::mesh_data& mesh, uint32_t vertex)
    {
        corner position{};
        std::memcpy(
            position.data(), mesh.vertex_bytes.data() + std::size_t{vertex} * mesh.vertex_stride, sizeof(float) * 3);
        return position;
    }

    // The positions each triangle draws, in drawing order.
    std::vector<std::array<corner, 3>> drawn_triangles(const assets::mesh_data& mesh)
    {
        std::vector<std::array<corner, 3>> triangles;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        {
            triangles.push_back({position_of(mesh, mesh.indices[i]),
                                 position_of(mesh, mesh.indices[i + 1]),
                                 position_of(mesh, mesh.indices[i + 2])});
        }
        return triangles;
    }

    float edge(const core::math::vec2& a, const core::math::vec2& b, const core::math::vec2& p)
    {
        return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
    }

    // The most triangles covering one sample of a @p grid x @p grid lattice of
    // the unit square, counting only samples strictly inside a triangle, so
    // two triangles of one chart that share an edge never count twice.
    int most_coverage(const assets::mesh_data& mesh, int grid)
    {
        std::vector<int> coverage(static_cast<std::size_t>(grid) * grid, 0);
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        {
            const core::math::vec2 a = mesh.lightmap_uvs[mesh.indices[i]];
            const core::math::vec2 b = mesh.lightmap_uvs[mesh.indices[i + 1]];
            const core::math::vec2 c = mesh.lightmap_uvs[mesh.indices[i + 2]];
            const float area = edge(a, b, c);
            if (area == 0.0f)
            {
                continue;
            }
            for (int y = 0; y < grid; ++y)
            {
                for (int x = 0; x < grid; ++x)
                {
                    const core::math::vec2 p{(static_cast<float>(x) + 0.5f) / static_cast<float>(grid),
                                             (static_cast<float>(y) + 0.5f) / static_cast<float>(grid)};
                    const float wa = edge(b, c, p) / area;
                    const float wb = edge(c, a, p) / area;
                    const float wc = edge(a, b, p) / area;
                    constexpr float inside = 1e-4f;
                    if (wa > inside && wb > inside && wc > inside)
                    {
                        ++coverage[static_cast<std::size_t>(y) * grid + x];
                    }
                }
            }
        }
        return *std::max_element(coverage.begin(), coverage.end());
    }

    std::size_t vertex_count(const assets::mesh_data& mesh)
    {
        return mesh.vertex_bytes.size() / mesh.vertex_stride;
    }

    // What xatlas allocated while an allocation_watch lived, and how much of it on a thread other than the watch's.
    std::thread::id watching_thread;
    std::atomic<std::size_t> watched_allocations{0};
    std::atomic<std::size_t> allocations_elsewhere{0};

    void* watched_realloc(void* memory, std::size_t size)
    {
        watched_allocations.fetch_add(1, std::memory_order_relaxed);
        if (std::this_thread::get_id() != watching_thread)
        {
            allocations_elsewhere.fetch_add(1, std::memory_order_relaxed);
        }
        return std::realloc(memory, size);
    }

    void* plain_realloc(void* memory, std::size_t size)
    {
        return std::realloc(memory, size);
    }

    void plain_free(void* memory)
    {
        std::free(memory);
    }

    // Routes xatlas's allocations through watched_realloc while it lives, counting from zero, then back to the C
    // library's, which xatlas uses by default.
    struct allocation_watch
    {
        allocation_watch()
        {
            watching_thread = std::this_thread::get_id();
            watched_allocations = 0;
            allocations_elsewhere = 0;
            xatlas::SetAlloc(&watched_realloc, &plain_free);
        }

        ~allocation_watch()
        {
            xatlas::SetAlloc(&plain_realloc, &plain_free);
        }

        allocation_watch(const allocation_watch&) = delete;
        allocation_watch& operator=(const allocation_watch&) = delete;
        allocation_watch(allocation_watch&&) = delete;
        allocation_watch& operator=(allocation_watch&&) = delete;
    };

    // A one-triangle glTF whose TEXCOORD_1 is @p uv1, in @p directory.
    std::filesystem::path write_triangle_with_uv1(tests::temporary_directory& directory,
                                                  const std::array<core::math::vec2, 3>& uv1)
    {
        std::vector<std::byte> buffer(36 + 24 + 8);
        const std::array<float, 9> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
        std::memcpy(buffer.data(), positions.data(), 36);
        std::memcpy(buffer.data() + 36, uv1.data(), 24);
        const std::array<uint16_t, 3> indices{0, 1, 2};
        std::memcpy(buffer.data() + 60, indices.data(), 6);
        REQUIRE(core::os::write_file(directory.path() / "triangle.bin", buffer.data(), buffer.size()));
        directory.write_file("triangle.gltf", R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"mesh": 0}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_1": 1}, "indices": 2}]}],
    "buffers": [{"byteLength": 68, "uri": "triangle.bin"}],
    "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 36, "byteLength": 24},
                    {"buffer": 0, "byteOffset": 60, "byteLength": 6}],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                   "min": [0, 0, 0], "max": [1, 1, 0]},
                  {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"},
                  {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"}]
})");
        return directory.path() / "triangle.gltf";
    }
} // namespace

TEST_CASE("lightmap uv: a box unwraps into charts inside the unit square that do not overlap")
{
    const assets::mesh_data original =
        assets::mesh_generators::generate(assets::mesh_generators::box{2.0f, 1.0f, 3.0f});
    assets::mesh_data mesh = original;
    REQUIRE(assets::generate_lightmap_uvs(mesh));

    REQUIRE(mesh.lightmap_uvs.size() == vertex_count(mesh));
    CHECK(vertex_count(mesh) >= vertex_count(original));
    for (const core::math::vec2& uv : mesh.lightmap_uvs)
    {
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
    }
    CHECK(most_coverage(mesh, 256) == 1);
    // The split vertices are copies, so the mesh draws the same triangles.
    CHECK(drawn_triangles(mesh) == drawn_triangles(original));
    CHECK(mesh.vertex_stride == original.vertex_stride);
    CHECK(mesh.format == original.format);
}

TEST_CASE("lightmap uv: the same mesh unwraps to the same UVs every time")
{
    const assets::mesh_data original =
        assets::mesh_generators::generate(assets::mesh_generators::torus{1.0f, 0.4f, 16, 32});
    assets::mesh_data first = original;
    assets::mesh_data second = original;
    REQUIRE(assets::generate_lightmap_uvs(first));
    REQUIRE(assets::generate_lightmap_uvs(second));
    CHECK(first.vertex_bytes == second.vertex_bytes);
    CHECK(first.indices == second.indices);
    REQUIRE(first.lightmap_uvs.size() == second.lightmap_uvs.size());
    CHECK(std::memcmp(first.lightmap_uvs.data(),
                      second.lightmap_uvs.data(),
                      first.lightmap_uvs.size() * sizeof(core::math::vec2)) == 0);
    CHECK(most_coverage(first, 256) == 1);
}

TEST_CASE("lightmap uv: a mesh unwraps on the calling thread, with no thread of xatlas's own")
{
    // xatlas is built without its task scheduler, whose workers would take
    // part of the unwrap and whose destructor could wait on one of them
    // forever. An allocation on another thread would be such a worker's.
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::torus{1.0f, 0.4f, 16, 32});
    {
        const allocation_watch watch;
        REQUIRE(assets::generate_lightmap_uvs(mesh));
    }
    CHECK(watched_allocations.load() > 0);
    CHECK(allocations_elsewhere.load() == 0);
}

TEST_CASE("lightmap uv: geometry it cannot unwrap is left as it is")
{
    assets::mesh_data unindexed = assets::mesh_generators::generate(assets::mesh_generators::box{});
    unindexed.indices.clear();
    CHECK_FALSE(assets::generate_lightmap_uvs(unindexed));
    CHECK(unindexed.lightmap_uvs.empty());

    assets::mesh_data with_levels = assets::mesh_generators::generate(assets::mesh_generators::sphere{16, 32});
    REQUIRE(assets::generate_lods(with_levels) >= 2);
    const std::vector<std::byte> before = with_levels.vertex_bytes;
    CHECK_FALSE(assets::generate_lightmap_uvs(with_levels));
    CHECK(with_levels.vertex_bytes == before);
    CHECK(with_levels.lightmap_uvs.empty());
}

TEST_CASE("lightmap uv: morph target offsets follow the vertices they were split from")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::box{});
    // Each vertex's offset is its own position, so a split vertex is easy to
    // check against the copy it came from.
    assets::morph_target target;
    target.name = "grow";
    for (uint32_t vertex = 0; vertex < vertex_count(mesh); ++vertex)
    {
        const corner position = position_of(mesh, vertex);
        target.positions.emplace_back(position[0], position[1], position[2]);
    }
    mesh.morph_targets.push_back(target);
    REQUIRE(assets::generate_lightmap_uvs(mesh));
    REQUIRE(mesh.morph_targets[0].positions.size() == vertex_count(mesh));
    for (uint32_t vertex = 0; vertex < vertex_count(mesh); ++vertex)
    {
        const corner position = position_of(mesh, vertex);
        const core::math::vec3 offset = mesh.morph_targets[0].positions[vertex];
        CHECK(offset.x == position[0]);
        CHECK(offset.y == position[1]);
        CHECK(offset.z == position[2]);
    }
    CHECK(mesh.morph_targets[0].normals.empty());
}

TEST_CASE("lightmap uv: optimising a mesh moves its lightmap UVs with their vertices")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{12, 24});
    REQUIRE(assets::generate_lightmap_uvs(mesh));
    // Every corner of every triangle, as its position and lightmap UV.
    const auto corners = [](const assets::mesh_data& geometry)
    {
        std::multiset<std::array<float, 5>> result;
        for (const uint32_t index : geometry.indices)
        {
            const corner position = position_of(geometry, index);
            const core::math::vec2 uv = geometry.lightmap_uvs[index];
            result.insert({position[0], position[1], position[2], uv.x, uv.y});
        }
        return result;
    };
    const auto before = corners(mesh);
    REQUIRE(assets::optimize_mesh(mesh));
    CHECK(mesh.lightmap_uvs.size() == vertex_count(mesh));
    CHECK(corners(mesh) == before);
}

TEST_CASE("lightmap uv: a glTF's TEXCOORD_1 imports as lightmap UVs only when asked, and only inside [0, 1]")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = write_triangle_with_uv1(
        directory, {core::math::vec2{0.25f, 0.5f}, core::math::vec2{0.75f, 0.5f}, core::math::vec2{0.25f, 1.0f}});

    CHECK(assets::import_gltf(file).primitives.at(0).geometry.lightmap_uvs.empty());

    assets::gltf_import_options options;
    options.lightmap_uvs = true;
    const assets::mesh_data geometry = assets::import_gltf(file, options).primitives.at(0).geometry;
    REQUIRE(geometry.lightmap_uvs.size() == vertex_count(geometry));
    for (uint32_t vertex = 0; vertex < vertex_count(geometry); ++vertex)
    {
        // The importer may reorder or split vertices, so each UV is matched to
        // its corner by position.
        const corner position = position_of(geometry, vertex);
        const core::math::vec2 expected = position[0] == 1.0f   ? core::math::vec2{0.75f, 0.5f}
                                          : position[1] == 1.0f ? core::math::vec2{0.25f, 1.0f}
                                                                : core::math::vec2{0.25f, 0.5f};
        CHECK(geometry.lightmap_uvs[vertex].x == expected.x);
        CHECK(geometry.lightmap_uvs[vertex].y == expected.y);
    }

    tests::temporary_directory outside;
    const std::filesystem::path tiled = write_triangle_with_uv1(
        outside, {core::math::vec2{0.0f, 0.0f}, core::math::vec2{2.0f, 0.0f}, core::math::vec2{0.0f, 1.0f}});
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(assets::import_gltf(tiled, options).primitives.at(0).geometry.lightmap_uvs.empty());
}

TEST_CASE("lightmap uv: a cooked model carries its lightmap UVs")
{
    assets::gltf_document document;
    document.identity = "gltf:box";
    assets::gltf_primitive primitive;
    primitive.key = document.identity + "#mesh0/prim0";
    primitive.geometry = assets::mesh_generators::generate(assets::mesh_generators::box{});
    REQUIRE(assets::generate_lightmap_uvs(primitive.geometry));
    document.primitives.push_back(primitive);

    const std::vector<std::byte> bytes = assets::write_cooked_model(document, {}, {});
    const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const assets::gltf_document read =
        assets::read_cooked_model(text, "box.gltf", [](const std::string&) { return std::optional<assets::image>{}; });
    REQUIRE(read.primitives.size() == 1);
    const std::vector<core::math::vec2>& uvs = read.primitives[0].geometry.lightmap_uvs;
    REQUIRE(uvs.size() == primitive.geometry.lightmap_uvs.size());
    CHECK(std::memcmp(uvs.data(), primitive.geometry.lightmap_uvs.data(), uvs.size() * sizeof(core::math::vec2)) == 0);
}
