// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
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

    // The triangle above with one image, the samplers in @p samplers_json (a JSON array) and one texture per entry
    // of @p texture_samplers, each naming that sampler (or none, for -1).
    std::string triangle_with_samplers_gltf(const std::string& samplers_json, const std::vector<int>& texture_samplers)
    {
        std::string textures;
        for (const int sampler : texture_samplers)
        {
            textures += textures.empty() ? "" : ", ";
            textures +=
                sampler < 0 ? R"({"source": 0})" : R"({"source": 0, "sampler": )" + std::to_string(sampler) + "}";
        }
        std::string text = triangle_gltf();
        text.erase(text.rfind('}'));
        text += R"(,
    "images": [{"uri": "pixel.png"}],
    "samplers": )" +
                samplers_json + R"(,
    "textures": [)" +
                textures + "]\n}";
        return text;
    }

    // Whether the log ring holds a message from the glTF importer holding @p text.
    bool logged(std::string_view text)
    {
        for (const core::logging::record& message : core::logging::recent_messages())
        {
            if (message.text.find("gltf:") != std::string::npos && message.text.find(text) != std::string::npos)
            {
                return true;
            }
        }
        return false;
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

    // The suite logs at error; the check needs warnings to reach the ring.
    const tests::scoped_log_level loud{core::logging::verbosity::warn};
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

TEST_CASE("gltf importer: the KHR_materials extensions are read, their colour textures sRGB and the rest linear")
{
    tests::temporary_directory directory;
    directory.write_file("pixel.png", pixel_png());
    std::string text = triangle_with_materials_gltf(R"([
        {"name": "car_paint", "extensions": {
            "KHR_materials_clearcoat": {"clearcoatFactor": 0.8, "clearcoatTexture": {"index": 1},
                                        "clearcoatRoughnessFactor": 0.1, "clearcoatRoughnessTexture": {"index": 1},
                                        "clearcoatNormalTexture": {"index": 1, "scale": 0.5}},
            "KHR_materials_specular": {"specularFactor": 0.7, "specularTexture": {"index": 1},
                                       "specularColorFactor": [1.0, 0.9, 0.8], "specularColorTexture": {"index": 0}},
            "KHR_materials_ior": {"ior": 1.45}}},
        {"name": "velvet", "extensions": {
            "KHR_materials_sheen": {"sheenColorFactor": [0.9, 0.2, 0.3], "sheenColorTexture": {"index": 0},
                                    "sheenRoughnessFactor": 0.6, "sheenRoughnessTexture": {"index": 1}},
            "KHR_materials_anisotropy": {"anisotropyStrength": 0.5, "anisotropyRotation": 1.25,
                                         "anisotropyTexture": {"index": 1}}}},
        {"name": "glass", "extensions": {
            "KHR_materials_transmission": {"transmissionFactor": 1.0, "transmissionTexture": {"index": 1}},
            "KHR_materials_volume": {"thicknessFactor": 0.2, "thicknessTexture": {"index": 1},
                                     "attenuationDistance": 0.5, "attenuationColor": [0.6, 0.8, 0.9]}}},
        {"name": "clear_glass", "extensions": {"KHR_materials_volume": {"thicknessFactor": 1.0}}},
        {"name": "plain"},
        {"name": "leaf", "extensions": {
            "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.4,
                                                   "diffuseTransmissionTexture": {"index": 1},
                                                   "diffuseTransmissionColorFactor": [0.5, 0.9, 0.2],
                                                   "diffuseTransmissionColorTexture": {"index": 0}}}}
    ])");
    text.erase(text.rfind('}'));
    text += R"(,
    "extensionsUsed": ["KHR_materials_clearcoat", "KHR_materials_specular", "KHR_materials_ior",
                       "KHR_materials_sheen", "KHR_materials_anisotropy", "KHR_materials_transmission",
                       "KHR_materials_volume", "KHR_materials_diffuse_transmission"],
    "images": [{"uri": "pixel.png"}],
    "textures": [{"source": 0}, {"source": 0}]
})";
    const std::filesystem::path file = directory.write_file("extensions.gltf", text);

    // At info, so the warnings and the note about what is not drawn reach the ring.
    const tests::scoped_log_level loud{core::logging::verbosity::info};
    core::logging::clear_recent_messages();
    const assets::gltf_document document = assets::import_gltf(file);
    CHECK_FALSE(importer_warned());
    // The clear coat, the specular and the ior are drawn, so the car paint
    // is not noted.
    CHECK_FALSE(logged("material 'car_paint' of"));
    CHECK_FALSE(logged("KHR_materials_clearcoat"));
    // Every extension is drawn, so no material is noted.
    CHECK_FALSE(logged("material 'velvet' of"));
    CHECK_FALSE(logged("material 'glass' of"));
    CHECK_FALSE(logged("material 'leaf' of"));
    CHECK_FALSE(logged("read but not drawn"));
    CHECK_FALSE(logged("KHR_materials_sheen"));
    CHECK_FALSE(logged("KHR_materials_anisotropy"));
    CHECK_FALSE(logged("material 'plain' of"));
    REQUIRE(document.materials.size() == 6);
    REQUIRE(document.textures.size() == 2);
    CHECK(document.textures[0].space == assets::color_space::srgb);
    CHECK(document.textures[1].space == assets::color_space::linear);

    const assets::gltf_material& paint = document.materials[0];
    REQUIRE(paint.clearcoat.has_value());
    CHECK(paint.clearcoat->factor == doctest::Approx(0.8f));
    CHECK(paint.clearcoat->texture == 1);
    CHECK(paint.clearcoat->roughness_factor == doctest::Approx(0.1f));
    CHECK(paint.clearcoat->roughness_texture == 1);
    CHECK(paint.clearcoat->normal_texture == 1);
    CHECK(paint.clearcoat->normal_scale == doctest::Approx(0.5f));
    REQUIRE(paint.specular.has_value());
    CHECK(paint.specular->factor == doctest::Approx(0.7f));
    CHECK(paint.specular->texture == 1);
    CHECK(paint.specular->color_factor.y == doctest::Approx(0.9f));
    CHECK(paint.specular->color_texture == 0);
    REQUIRE(paint.ior.has_value());
    CHECK(*paint.ior == doctest::Approx(1.45f));
    CHECK_FALSE(paint.sheen.has_value());

    const assets::gltf_material& velvet = document.materials[1];
    REQUIRE(velvet.sheen.has_value());
    CHECK(velvet.sheen->color_factor.x == doctest::Approx(0.9f));
    CHECK(velvet.sheen->color_texture == 0);
    CHECK(velvet.sheen->roughness_factor == doctest::Approx(0.6f));
    CHECK(velvet.sheen->roughness_texture == 1);
    REQUIRE(velvet.anisotropy.has_value());
    CHECK(velvet.anisotropy->strength == doctest::Approx(0.5f));
    CHECK(velvet.anisotropy->rotation == doctest::Approx(1.25f));
    CHECK(velvet.anisotropy->texture == 1);

    const assets::gltf_material& glass = document.materials[2];
    REQUIRE(glass.transmission.has_value());
    CHECK(glass.transmission->factor == doctest::Approx(1.0f));
    CHECK(glass.transmission->texture == 1);
    REQUIRE(glass.volume.has_value());
    CHECK(glass.volume->thickness_factor == doctest::Approx(0.2f));
    CHECK(glass.volume->thickness_texture == 1);
    CHECK(glass.volume->attenuation_distance == doctest::Approx(0.5f));
    CHECK(glass.volume->attenuation_color.z == doctest::Approx(0.9f));

    // An absent attenuation distance is infinite.
    REQUIRE(document.materials[3].volume.has_value());
    CHECK(std::isinf(document.materials[3].volume->attenuation_distance));

    const assets::gltf_material& plain = document.materials[4];
    CHECK_FALSE(plain.clearcoat.has_value());
    CHECK_FALSE(plain.sheen.has_value());
    CHECK_FALSE(plain.anisotropy.has_value());
    CHECK_FALSE(plain.specular.has_value());
    CHECK_FALSE(plain.transmission.has_value());
    CHECK_FALSE(plain.volume.has_value());
    CHECK_FALSE(plain.diffuse_transmission.has_value());
    CHECK_FALSE(plain.ior.has_value());

    const assets::gltf_material& leaf = document.materials[5];
    REQUIRE(leaf.diffuse_transmission.has_value());
    CHECK(leaf.diffuse_transmission->factor == doctest::Approx(0.4f));
    CHECK(leaf.diffuse_transmission->texture == 1);
    CHECK(leaf.diffuse_transmission->color_factor.y == doctest::Approx(0.9f));
    CHECK(leaf.diffuse_transmission->color_texture == 0);
}

TEST_CASE("gltf importer: an alpha-channel slot shares a colour texture without a warning, as the spec packs them")
{
    tests::temporary_directory directory;
    directory.write_file("pixel.png", pixel_png());
    // Sheen colour (RGB, sRGB) with sheen roughness (A), and specular colour
    // (RGB, sRGB) with specular (A), each pair in one texture; a texture
    // read for alpha alone loads linear.
    std::string text = triangle_with_materials_gltf(R"([
        {"name": "packed", "extensions": {
            "KHR_materials_sheen": {"sheenColorFactor": [1, 1, 1], "sheenColorTexture": {"index": 0},
                                    "sheenRoughnessTexture": {"index": 0}},
            "KHR_materials_specular": {"specularColorTexture": {"index": 1}, "specularTexture": {"index": 1}}}},
        {"name": "alpha_only", "extensions": {"KHR_materials_specular": {"specularTexture": {"index": 2}}}}
    ])");
    text.erase(text.rfind('}'));
    text += R"(,
    "images": [{"uri": "pixel.png"}],
    "textures": [{"source": 0}, {"source": 0}, {"source": 0}]
})";
    const std::filesystem::path file = directory.write_file("packed.gltf", text);

    const tests::scoped_log_level loud{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    const assets::gltf_document document = assets::import_gltf(file);
    CHECK_FALSE(importer_warned());
    REQUIRE(document.textures.size() == 3);
    CHECK(document.textures[0].space == assets::color_space::srgb);
    CHECK(document.textures[1].space == assets::color_space::srgb);
    CHECK(document.textures[2].space == assets::color_space::linear);
}

TEST_CASE("gltf importer: each texture carries its sampler's wrap modes and filters, the default without one")
{
    tests::temporary_directory directory;
    directory.write_file("pixel.png", pixel_png());
    // Every wrap mode and every minFilter, a nearest magFilter, a sampler
    // that leaves its filters to the viewer and a texture without one.
    const std::filesystem::path file = directory.write_file("samplers.gltf",
                                                            triangle_with_samplers_gltf(R"([
        {"wrapS": 33071, "wrapT": 33648, "magFilter": 9728, "minFilter": 9728},
        {"wrapS": 33648, "wrapT": 10497, "magFilter": 9729, "minFilter": 9729},
        {"minFilter": 9984},
        {"minFilter": 9985},
        {"minFilter": 9986},
        {"minFilter": 9987, "magFilter": 9729},
        {}
    ])",
                                                                                        {0, 1, 2, 3, 4, 5, 6, -1}));

    const tests::scoped_log_level loud{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    const assets::gltf_document document = assets::import_gltf(file);
    CHECK_FALSE(importer_warned());
    REQUIRE(document.textures.size() == 8);

    using assets::texture_filter;
    using assets::texture_mip_filter;
    using assets::texture_wrap;
    const assets::texture_sampler& clamped = document.textures[0].sampler;
    CHECK(clamped.wrap_u == texture_wrap::clamp_to_edge);
    CHECK(clamped.wrap_v == texture_wrap::mirrored_repeat);
    CHECK(clamped.mag_filter == texture_filter::nearest);
    CHECK(clamped.min_filter == texture_filter::nearest);
    CHECK(clamped.mip_filter == texture_mip_filter::none);

    const assets::texture_sampler& mirrored = document.textures[1].sampler;
    CHECK(mirrored.wrap_u == texture_wrap::mirrored_repeat);
    CHECK(mirrored.wrap_v == texture_wrap::repeat);
    CHECK(mirrored.mag_filter == texture_filter::linear);
    CHECK(mirrored.min_filter == texture_filter::linear);
    CHECK(mirrored.mip_filter == texture_mip_filter::none);

    // The mipmapped minFilters: NEAREST_MIPMAP_NEAREST, LINEAR_MIPMAP_NEAREST
    // and NEAREST_MIPMAP_LINEAR, each with the default wrap and magFilter.
    const assets::texture_sampler& nearest_nearest = document.textures[2].sampler;
    CHECK(nearest_nearest.min_filter == texture_filter::nearest);
    CHECK(nearest_nearest.mip_filter == texture_mip_filter::nearest);
    CHECK(nearest_nearest.mag_filter == texture_filter::linear);
    CHECK(nearest_nearest.wrap_u == texture_wrap::repeat);
    const assets::texture_sampler& linear_nearest = document.textures[3].sampler;
    CHECK(linear_nearest.min_filter == texture_filter::linear);
    CHECK(linear_nearest.mip_filter == texture_mip_filter::nearest);
    const assets::texture_sampler& nearest_linear = document.textures[4].sampler;
    CHECK(nearest_linear.min_filter == texture_filter::nearest);
    CHECK(nearest_linear.mip_filter == texture_mip_filter::linear);

    // LINEAR_MIPMAP_LINEAR with a linear magFilter, filters left to the
    // viewer, and no sampler at all are each the default.
    CHECK(document.textures[5].sampler == assets::texture_sampler{});
    CHECK(document.textures[6].sampler == assets::texture_sampler{});
    CHECK(document.textures[7].sampler == assets::texture_sampler{});
}

TEST_CASE("gltf importer: a sampler value glTF does not define is warned about and read as the default")
{
    tests::temporary_directory directory;
    directory.write_file("pixel.png", pixel_png());
    const std::filesystem::path file = directory.write_file(
        "bad_sampler.gltf",
        triangle_with_samplers_gltf(R"([{"wrapS": 12345, "wrapT": 33071, "magFilter": 9987, "minFilter": 1}])", {0}));

    const tests::scoped_log_level loud{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    const assets::gltf_document document = assets::import_gltf(file);
    CHECK(logged("has wrapS 12345, which glTF does not define"));
    CHECK(logged("has magFilter 9987, which glTF does not define"));
    CHECK(logged("has minFilter 1, which glTF does not define"));
    REQUIRE(document.textures.size() == 1);
    // The values it knows are kept.
    assets::texture_sampler expected{};
    expected.wrap_v = assets::texture_wrap::clamp_to_edge;
    CHECK(document.textures[0].sampler == expected);
}
