// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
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

    // A 1x1 RGBA PNG whose one pixel is (255, 128, 64, 255).
    constexpr unsigned char k_pixel_png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
        0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xdf, 0xe0, 0xf0, 0x1f, 0x00, 0x07, 0x00, 0x02, 0xbf,
        0x2b, 0xd7, 0xc7, 0xe2, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    std::string_view pixel_png()
    {
        return {reinterpret_cast<const char*>(k_pixel_png), sizeof(k_pixel_png)};
    }

    // The triangle above with one material whose base colour samples the image file at @p image_uri.
    std::string textured_triangle_gltf(const std::string& image_uri)
    {
        std::string text = triangle_gltf();
        text.erase(text.rfind('}'));
        text += R"(,
    "images": [{"uri": ")" +
                image_uri + R"("}],
    "textures": [{"source": 0}],
    "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}]
})";
        return text;
    }

    // The triangle above with the materials in @p materials_json (a JSON array), its primitive drawn with the
    // first.
    std::string triangle_with_materials_gltf(const std::string& materials_json)
    {
        std::string text = triangle_gltf();
        text.replace(text.find(R"("indices": 1})"), std::strlen(R"("indices": 1})"), R"("indices": 1, "material": 0})");
        text.erase(text.rfind('}'));
        text += R"(,
    "materials": )" +
                materials_json + "\n}";
        return text;
    }

    // Whether the log ring holds a warning from the glTF importer.
    bool importer_warned()
    {
        for (const core::logging::record& message : core::logging::recent_messages())
        {
            if (message.level >= core::logging::verbosity::warn && message.text.find("gltf:") != std::string::npos)
            {
                return true;
            }
        }
        return false;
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

TEST_CASE("gltf importer: a model and its image file load from a directory with non-ASCII characters")
{
    tests::temporary_directory directory;
    // The image's URI is percent-encoded UTF-8, as glTF writes a non-ASCII file name.
    const std::filesystem::path file = directory.write_file(
        "modèle ž 模型/triangle.gltf", textured_triangle_gltf("tekstura%20%C5%BE%20%E6%A8%A1%E5%9E%8B.png"));
    const std::filesystem::path image_file = directory.write_file("modèle ž 模型/tekstura ž 模型.png", pixel_png());

    const assets::gltf_document document = assets::import_gltf(file);
    REQUIRE(document.images.size() == 1);
    const assets::gltf_image& image = document.images.front();
    CHECK(image.file.filename() == image_file.filename());
    REQUIRE(image.pixels.has_value());
    CHECK(image.pixels->get_width() == 1);
    CHECK(image.pixels->get_height() == 1);
}

TEST_CASE("gltf importer: alpha mode, alpha cutoff and double-sided are carried without a warning")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("alpha.gltf", triangle_with_materials_gltf(R"([
        {"name": "leaves", "alphaMode": "MASK", "alphaCutoff": 0.25, "doubleSided": true},
        {"name": "glass", "alphaMode": "BLEND"},
        {"name": "fence", "alphaMode": "MASK"},
        {"name": "stone"}
    ])"));

    core::logging::clear_recent_messages();
    const assets::gltf_document document = assets::import_gltf(file);
    CHECK_FALSE(importer_warned());

    REQUIRE(document.materials.size() == 4);
    const assets::gltf_material& leaves = document.materials[0];
    CHECK(leaves.alpha_mode == assets::gltf_alpha_mode::mask);
    CHECK(leaves.alpha_cutoff == doctest::Approx(0.25f));
    CHECK(leaves.double_sided);

    const assets::gltf_material& glass = document.materials[1];
    CHECK(glass.alpha_mode == assets::gltf_alpha_mode::blend);
    CHECK_FALSE(glass.double_sided);

    // alphaCutoff defaults to 0.5 when a masked material names none.
    const assets::gltf_material& fence = document.materials[2];
    CHECK(fence.alpha_mode == assets::gltf_alpha_mode::mask);
    CHECK(fence.alpha_cutoff == doctest::Approx(0.5f));

    const assets::gltf_material& stone = document.materials[3];
    CHECK(stone.alpha_mode == assets::gltf_alpha_mode::opaque);
    CHECK_FALSE(stone.double_sided);
}
