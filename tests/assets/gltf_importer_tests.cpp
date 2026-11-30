// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <assets/vertex.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // The buffer of the triangle below: three vec3 positions at offset 0 and three uint16 indices at offset 36.
    constexpr const char* k_triangle_buffer =
        "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=";

    // One triangle in the z = 0 plane, its buffer read from @p buffer_uri (by default the data URI above, so the
    // file needs no companion buffer).
    std::string triangle_gltf(const std::string& buffer_uri = k_triangle_buffer)
    {
        return R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "triangle", "mesh": 0, "translation": [1, 2, 3]}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
    "buffers": [{"byteLength": 44, "uri": ")" +
               buffer_uri + R"("}],
    "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 36, "byteLength": 6}],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                   "min": [0, 0, 0], "max": [1, 1, 0]},
                  {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}]
})";
    }
} // namespace

TEST_CASE("gltf importer: a minimal triangle imports with generated normals and tangents")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("triangle.gltf", triangle_gltf());

    const assets::gltf_document document = assets::import_gltf(file);
    REQUIRE(document.primitives.size() == 1);
    const assets::mesh_data& mesh = document.primitives.front().geometry;
    CHECK(mesh.format == assets::vertex_format::position_uv_normal_tangent);
    REQUIRE(mesh.vertex_stride == sizeof(assets::vertex_position_uv_normal_tangent));
    REQUIRE(mesh.vertex_bytes.size() == 3 * sizeof(assets::vertex_position_uv_normal_tangent));
    CHECK(mesh.indices == std::vector<uint32_t>{0, 1, 2});

    std::vector<assets::vertex_position_uv_normal_tangent> vertices(3);
    std::memcpy(vertices.data(), mesh.vertex_bytes.data(), mesh.vertex_bytes.size());
    CHECK(vertices[1].pos.x == 1.0f);
    CHECK(vertices[2].pos.y == 1.0f);
    for (const auto& vertex : vertices)
    {
        // Counter-clockwise in the xy plane: the flat normal points along +z.
        CHECK(vertex.normal.z == doctest::Approx(1.0f));
    }

    REQUIRE(document.nodes.size() == 1);
    CHECK(document.root_nodes == std::vector<std::size_t>{0});
    CHECK(document.identity.rfind("gltf:", 0) == 0);
}

TEST_CASE("gltf importer: unreadable, malformed and invalid files throw instead of crashing")
{
    // The importer logs an error before it throws; here that error is the expected outcome.
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    tests::temporary_directory directory;

    SUBCASE("a file that does not exist")
    {
        CHECK_THROWS_AS(assets::import_gltf(directory.path() / "missing.gltf"), std::runtime_error);
    }

    SUBCASE("text that is not JSON")
    {
        const auto file = directory.write_file("broken.gltf", "{ \"asset\": { \"version\": ");
        CHECK_THROWS_AS(assets::import_gltf(file), std::runtime_error);
    }

    SUBCASE("a binary file with a bad header")
    {
        const auto file = directory.write_file("broken.glb", std::string{"glTF\x02\x00\x00\x00\x10", 9});
        CHECK_THROWS_AS(assets::import_gltf(file), std::runtime_error);
    }

    SUBCASE("a buffer file that is missing")
    {
        const auto file = directory.write_file("external.gltf", triangle_gltf("missing.bin"));
        CHECK_THROWS_AS(assets::import_gltf(file), std::runtime_error);
    }

    SUBCASE("an accessor that reads past the end of its buffer view")
    {
        std::string text = triangle_gltf();
        const std::string count = R"("count": 3, "type": "VEC3")";
        text.replace(text.find(count), count.size(), R"("count": 300, "type": "VEC3")");
        const auto file = directory.write_file("overrun.gltf", text);
        CHECK_THROWS_AS(assets::import_gltf(file), std::runtime_error);
    }
}
