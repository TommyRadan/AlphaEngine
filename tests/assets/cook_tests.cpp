// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <assets/cook.hpp>
#include <assets/cooked_model.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/engine_content.hpp>
#include <assets/foliage.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/ktx2_writer.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/motion_database.hpp>
#include <assets/scene_objects.hpp>
#include <assets/terrain.hpp>
#include <assets/texture_decode.hpp>
#include <assets/virtual_texture.hpp>
#include <assets/world_layout.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/curve.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/directory_mount.hpp>
#include <core/vfs/vfs.hpp>
#include <tests/support/test_support.hpp>

#if ALPHA_WITH_PHYSICS
#include <assets/navmesh_build.hpp>
#include <assets/navmesh_data.hpp>
#endif

namespace
{
    // A @p width x @p height image whose texels encode their position.
    assets::image gradient(uint32_t width, uint32_t height)
    {
        assets::image out{width, height, assets::color{0, 0, 0, 255}};
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                out.set_pixel(
                    x, y, assets::color{static_cast<uint8_t>(x * 16), static_cast<uint8_t>(y * 16), 128, 200});
            }
        }
        return out;
    }

    std::vector<std::byte> image_bytes(const assets::image& source)
    {
        std::vector<std::byte> bytes(static_cast<std::size_t>(source.get_width()) * source.get_height() * 4u);
        std::memcpy(bytes.data(), source.get_pixels(), bytes.size());
        return bytes;
    }

    assets::decoded_texture decode(const std::vector<std::byte>& file, assets::color_space space)
    {
        return assets::decode_ktx2(file.data(), file.size(), space, assets::compressed_format_support{}, "test.ktx2");
    }

    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    // Copies the crate model, its buffer, its texture and the scene that draws it (a copy of the sample games' crate
    // project, tests/fixtures/sample_content/) into @p root.
    void copy_crate_content(const std::filesystem::path& root)
    {
        const std::filesystem::path content =
            std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "sample_content";
        for (const char* file :
             {"models/crate.gltf", "models/crate.bin", "textures/crate.png", "scenes/crate.scene.json"})
        {
            std::filesystem::create_directories((root / file).parent_path());
            std::filesystem::copy_file(content / file, root / file);
        }
    }
} // namespace

TEST_CASE("cook: a mip chain halves down to 1x1, averaging the texels each level covers")
{
    const assets::image base = gradient(5, 2);
    const std::vector<assets::image> chain = assets::build_mip_chain(base);
    REQUIRE(chain.size() == 3);
    CHECK(chain[1].get_width() == 2);
    CHECK(chain[1].get_height() == 1);
    CHECK(chain[2].get_width() == 1);
    CHECK(chain[2].get_height() == 1);
    // Level 1 texel (0, 0) averages base texels (0..1, 0..1): x 0 and 16 -> 8, y 0 and 16 -> 8.
    const assets::color texel = chain[1].get_pixel(0, 0);
    CHECK(texel.r == 8);
    CHECK(texel.g == 8);
    CHECK(texel.b == 128);
    CHECK(texel.a == 200);
    CHECK(assets::build_mip_chain(assets::image{}).empty());
}

TEST_CASE("cook: a KTX2 file written for an image decodes back to the same levels in either colour space")
{
    const assets::image base = gradient(8, 4);
    const std::vector<assets::image> chain = assets::build_mip_chain(base);
    for (const assets::color_space space : {assets::color_space::srgb, assets::color_space::linear})
    {
        CAPTURE(static_cast<int>(space));
        const std::vector<std::byte> file = assets::encode_ktx2_rgba8(base, space, true);
        const assets::decoded_texture decoded = decode(file, space);
        REQUIRE(decoded.has_levels());
        CHECK(decoded.format == assets::texel_format::rgba8);
        CHECK(decoded.width == 8);
        CHECK(decoded.height == 4);
        REQUIRE(decoded.levels.size() == chain.size());
        for (std::size_t i = 0; i < chain.size(); ++i)
        {
            CHECK(decoded.levels[i] == image_bytes(chain[i]));
        }
    }

    // Without mip maps, a single level, which decodes as an image for the device to complete.
    const assets::decoded_texture single =
        decode(assets::encode_ktx2_rgba8(base, assets::color_space::srgb, false), assets::color_space::srgb);
    CHECK_FALSE(single.has_levels());
    CHECK(image_bytes(single.image) == image_bytes(base));
    CHECK(assets::encode_ktx2_rgba8(assets::image{}, assets::color_space::srgb, true).empty());
}

TEST_CASE("cook: a cooked model reads back as the document it was written from")
{
    assets::gltf_document source;
    source.identity = "gltf:" + core::default_vfs().canonical_key("models/thing.glb");
    source.nodes.resize(2);
    source.nodes[0].name = "root";
    source.nodes[0].children = {1};
    source.nodes[0].translation = core::math::vec3{1.0f, 2.0f, 3.0f};
    source.nodes[1].name = "child";
    source.nodes[1].parent = 0;
    source.nodes[1].primitives = {0};
    source.nodes[1].skin = 0;
    source.root_nodes = {0};

    assets::gltf_primitive primitive;
    primitive.key = source.identity + "#mesh0/prim0";
    primitive.geometry.vertex_bytes = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    primitive.geometry.indices = {0, 1, 2, 2, 1, 0};
    primitive.geometry.lods = {assets::mesh_lod{0, 3, 0.0f}, assets::mesh_lod{3, 3, 0.25f}};
    assets::mesh_cluster cluster;
    cluster.first_index = 0;
    cluster.index_count = 3;
    cluster.bounds = core::math::aabb{core::math::vec3{-1.0f, 0.0f, 0.0f}, core::math::vec3{1.0f, 1.0f, 0.5f}};
    cluster.sphere_center = core::math::vec3{0.0f, 0.5f, 0.25f};
    cluster.sphere_radius = 1.25f;
    cluster.cone_apex = core::math::vec3{0.0f, 0.0f, -1.0f};
    cluster.cone_axis = core::math::vec3{0.0f, 0.0f, 1.0f};
    cluster.cone_cutoff = 0.5f;
    cluster.lod_center = core::math::vec3{0.0f, 0.5f, 0.0f};
    cluster.lod_radius = 2.0f;
    cluster.lod_error = 0.125f;
    cluster.parent_center = core::math::vec3{0.0f, 1.0f, 0.0f};
    cluster.parent_radius = 3.0f;
    cluster.parent_error = 0.5f;
    primitive.geometry.clusters = {cluster};
    assets::mesh_cluster coarser = cluster;
    coarser.first_index = 3;
    coarser.lod_error = 0.5f;
    coarser.parent_error = std::numeric_limits<float>::max();
    primitive.geometry.cluster_hierarchy = {cluster, coarser};
    primitive.geometry.vertex_stride = 4;
    primitive.geometry.bounds =
        core::math::aabb{core::math::vec3{-1.0f, -2.0f, -3.0f}, core::math::vec3{1.0f, 2.0f, 3.0f}};
    primitive.skinned = true;
    primitive.material = 0;
    source.primitives.push_back(primitive);

    assets::gltf_material material;
    material.name = "paint";
    material.base_color_factor = core::math::vec4{0.5f, 0.25f, 1.0f, 0.75f};
    material.roughness_factor = 0.3f;
    material.base_color_texture = 0;
    material.normal_texture = 1;
    material.alpha_mode = assets::gltf_alpha_mode::mask;
    material.double_sided = true;
    source.materials.push_back(material);
    source.textures = {{.image = 0, .space = assets::color_space::srgb},
                       {.image = 1, .space = assets::color_space::linear}};

    // One image with a file of its own, one embedded.
    source.images.resize(2);
    source.images[0].file = core::os::utf8_path("/content/textures/paint.png");
    source.images[1].key = source.identity + "#image1";
    source.images[1].pixels = gradient(3, 2);

    assets::gltf_skin skin;
    skin.name = "rig";
    skin.joints = {0, assets::gltf_npos};
    skin.inverse_bind_matrices = {core::math::mat4{2.0f}};
    source.skins.push_back(skin);

    assets::gltf_animation animation;
    animation.name = "wave";
    assets::gltf_node_track track;
    track.node = 1;
    track.rotation.mode = core::math::interpolation::cubic_spline;
    track.rotation.keys = {{.time = 0.0f, .value = core::math::quat{}}, {.time = 1.5f, .value = core::math::quat{}}};
    track.translation.keys = {{.time = 0.25f, .value = core::math::vec3{0.0f, 1.0f, 0.0f}}};
    animation.tracks.push_back(track);
    source.animations.push_back(animation);

    const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    std::vector<std::string> requested;
    const assets::gltf_document read =
        assets::read_cooked_model(as_text(bytes),
                                  "models/thing.glb",
                                  [&requested](const std::string& path)
                                  {
                                      requested.push_back(path);
                                      return std::optional<assets::image>{gradient(2, 2)};
                                  });

    CHECK(read.identity == source.identity);
    REQUIRE(read.nodes.size() == 2);
    CHECK(read.nodes[0].name == "root");
    CHECK(read.nodes[0].children == std::vector<std::size_t>{1});
    CHECK(read.nodes[0].translation.y == 2.0f);
    CHECK(read.nodes[1].parent == 0);
    CHECK(read.nodes[1].skin == 0);
    CHECK(read.root_nodes == source.root_nodes);

    REQUIRE(read.primitives.size() == 1);
    CHECK(read.primitives[0].key == primitive.key);
    CHECK(read.primitives[0].geometry.vertex_bytes == primitive.geometry.vertex_bytes);
    CHECK(read.primitives[0].geometry.indices == primitive.geometry.indices);
    CHECK(read.primitives[0].geometry.vertex_stride == 4);
    REQUIRE(read.primitives[0].geometry.lods.size() == 2);
    CHECK(read.primitives[0].geometry.lods[1].first_index == 3);
    CHECK(read.primitives[0].geometry.lods[1].index_count == 3);
    CHECK(read.primitives[0].geometry.lods[1].error == 0.25f);
    REQUIRE(read.primitives[0].geometry.clusters.size() == 1);
    const assets::mesh_cluster& read_cluster = read.primitives[0].geometry.clusters[0];
    CHECK(read_cluster.index_count == 3);
    CHECK(read_cluster.bounds.max.z == 0.5f);
    CHECK(read_cluster.sphere_center.y == 0.5f);
    CHECK(read_cluster.sphere_radius == 1.25f);
    CHECK(read_cluster.cone_apex.z == -1.0f);
    CHECK(read_cluster.cone_axis.z == 1.0f);
    CHECK(read_cluster.cone_cutoff == 0.5f);
    CHECK(read_cluster.lod_radius == 2.0f);
    CHECK(read_cluster.lod_error == 0.125f);
    CHECK(read_cluster.parent_center.y == 1.0f);
    CHECK(read_cluster.parent_error == 0.5f);
    REQUIRE(read.primitives[0].geometry.cluster_hierarchy.size() == 2);
    CHECK(read.primitives[0].geometry.cluster_hierarchy[1].first_index == 3);
    CHECK(read.primitives[0].geometry.cluster_hierarchy[1].lod_error == 0.5f);
    CHECK(read.primitives[0].geometry.cluster_hierarchy[1].parent_error == std::numeric_limits<float>::max());
    REQUIRE(read.primitives[0].geometry.bounds.has_value());
    CHECK(read.primitives[0].geometry.bounds->min.z == -3.0f);
    CHECK(read.primitives[0].skinned);

    REQUIRE(read.materials.size() == 1);
    CHECK(read.materials[0].name == "paint");
    CHECK(read.materials[0].base_color_factor.w == 0.75f);
    CHECK(read.materials[0].roughness_factor == 0.3f);
    CHECK(read.materials[0].normal_texture == 1);
    CHECK(read.materials[0].metallic_roughness_texture == assets::gltf_npos);
    CHECK(read.materials[0].alpha_mode == assets::gltf_alpha_mode::mask);
    CHECK(read.materials[0].double_sided);
    REQUIRE(read.textures.size() == 2);
    CHECK(read.textures[1].space == assets::color_space::linear);

    // The file image is written relative to the content root and decoded through the loader; the embedded one
    // keeps its pixels and its key.
    REQUIRE(read.images.size() == 2);
    CHECK(requested == std::vector<std::string>{"textures/paint.png"});
    CHECK(read.images[0].file == std::filesystem::path{"textures/paint.png"});
    REQUIRE(read.images[0].pixels.has_value());
    CHECK(read.images[1].key == source.images[1].key);
    REQUIRE(read.images[1].pixels.has_value());
    CHECK(image_bytes(*read.images[1].pixels) == image_bytes(*source.images[1].pixels));

    REQUIRE(read.skins.size() == 1);
    CHECK(read.skins[0].joints == skin.joints);
    REQUIRE(read.skins[0].inverse_bind_matrices.size() == 1);
    CHECK(read.skins[0].inverse_bind_matrices[0].m[0] == 2.0f);
    REQUIRE(read.animations.size() == 1);
    REQUIRE(read.animations[0].tracks.size() == 1);
    CHECK(read.animations[0].tracks[0].rotation.mode == core::math::interpolation::cubic_spline);
    CHECK(read.animations[0].tracks[0].rotation.keys.size() == 2);
    CHECK(read.animations[0].tracks[0].rotation.keys[1].time == 1.5f);
    CHECK(read.animations[0].tracks[0].translation.keys[0].value.y == 1.0f);
}

TEST_CASE("cook: bytes that are not a whole cooked model are refused")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    const auto none = [](const std::string&) { return std::optional<assets::image>{}; };
    CHECK_THROWS_AS(assets::read_cooked_model("", "x.glb", none), std::runtime_error);
    CHECK_THROWS_AS(assets::read_cooked_model("not a model at all", "x.glb", none), std::runtime_error);

    assets::gltf_document empty;
    empty.nodes.resize(1);
    const std::vector<std::byte> bytes = assets::write_cooked_model(empty, "/content");
    const std::string_view whole = as_text(bytes);
    CHECK_NOTHROW(assets::read_cooked_model(whole, "x.glb", none));
    CHECK_THROWS_AS(assets::read_cooked_model(whole.substr(0, whole.size() - 1), "x.glb", none), std::runtime_error);
    std::string versioned{whole};
    versioned[8] = static_cast<char>(99);
    CHECK_THROWS_AS(assets::read_cooked_model(versioned, "x.glb", none), std::runtime_error);
}

TEST_CASE("cook: a project cooks into content with no source model or image, which the asset database reads")
{
    tests::temporary_directory source;
    copy_crate_content(source.path() / "content");
    source.write_file("content/notes.txt", "not an asset");
    source.write_file("project.json",
                      R"({"format": "alphaengine.project", "version": 1, "name": "Crate", "modules": ["camera"]})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report));
    }
    CHECK(report.ok());
    CHECK(report.textures == 1);
    CHECK(report.models == 1);
    CHECK(report.copied == 1);

    const nlohmann::json project = nlohmann::json::parse(tests::read_file(output.path() / "project.json"));
    CHECK(project["content_root"] == "content");
    CHECK(project["name"] == "Crate");
    CHECK(project["modules"] == nlohmann::json{"camera"});

    // No source glTF, buffer or image, and nothing no importer claims, reaches the cooked content.
    const std::filesystem::path content = output.path() / "content";
    for (const char* absent : {"models/crate.gltf", "models/crate.bin", "textures/crate.png", "notes.txt"})
    {
        CAPTURE(absent);
        CHECK_FALSE(std::filesystem::exists(content / absent));
    }
    CHECK(std::filesystem::exists(content / "scenes/crate.scene.json"));

    // The cooked root's database comes from the manifest, with the GUIDs the source metas hold.
    assets::asset_database original{source.path() / "content"};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        original.scan();
    }
    assets::asset_database cooked{content};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    CHECK(cooked.cooked());
    CHECK_FALSE(original.cooked());
    CHECK(cooked.records().size() == 3);
    const core::guid texture = original.guid_of("textures/crate.png").value();
    const core::guid model = original.guid_of("models/crate.gltf").value();
    CHECK(cooked.guid_of("textures/crate.png") == texture);
    CHECK(cooked.find(texture)->settings == assets::default_import_settings("texture"));
    CHECK(cooked.cooked_path_of("textures/crate.png") == "cooked/" + texture.to_string() + ".ktx2");
    CHECK(cooked.cooked_path_of("models/crate.gltf") == "cooked/" + model.to_string() + ".amodel");
    CHECK_FALSE(cooked.cooked_path_of("scenes/crate.scene.json").has_value());

    // The cooked texture is the source image with its mips, sRGB; the cooked model names its image by its path
    // under the content root, which reaches the cooked texture.
    const assets::image png{core::os::path_to_utf8(source.path() / "content/textures/crate.png")};
    std::vector<std::byte> ktx2;
    REQUIRE(core::os::read_file(content / *cooked.cooked_path_of("textures/crate.png"), ktx2));
    const assets::decoded_texture decoded = decode(ktx2, assets::color_space::srgb);
    REQUIRE(decoded.has_levels());
    CHECK(decoded.levels.size() == assets::build_mip_chain(png).size());
    CHECK(decoded.levels.front() == image_bytes(png));

    std::vector<std::byte> amodel;
    REQUIRE(core::os::read_file(content / *cooked.cooked_path_of("models/crate.gltf"), amodel));
    std::vector<std::string> images;
    const assets::gltf_document document = assets::read_cooked_model(as_text(amodel),
                                                                     "models/crate.gltf",
                                                                     [&images](const std::string& path)
                                                                     {
                                                                         images.push_back(path);
                                                                         return std::optional<assets::image>{};
                                                                     });
    CHECK(images == std::vector<std::string>{"textures/crate.png"});
    REQUIRE(document.primitives.size() == 1);
    CHECK(document.primitives[0].key == document.identity + "#mesh0/prim0");
    CHECK(document.primitives[0].geometry.indices.size() == 36);
}

TEST_CASE("cook: a project cooked into an archive holds the cooked content, which the asset database reads")
{
    tests::temporary_directory source;
    copy_crate_content(source.path() / "content");
    source.write_file("project.json",
                      R"({"format": "alphaengine.project", "version": 1, "name": "Crate", "modules": ["camera"]})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report, assets::cook_options{.archive = true}));
    }
    CHECK(report.ok());
    const nlohmann::json project = nlohmann::json::parse(tests::read_file(output.path() / "project.json"));
    CHECK(project["content_root"] == "content.apak");
    CHECK_FALSE(std::filesystem::exists(output.path() / "content"));

    const std::filesystem::path archive = output.path() / "content.apak";
    const core::archive_mount mount{archive};
    REQUIRE(mount.valid());
    CHECK(mount.exists("scenes/crate.scene.json"));
    CHECK(mount.exists(std::string{assets::asset_manifest_name}));
    for (const char* absent : {"models/crate.gltf", "models/crate.bin", "textures/crate.png"})
    {
        CAPTURE(absent);
        CHECK_FALSE(mount.exists(absent));
    }

    assets::asset_database cooked{archive, false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    CHECK(cooked.cooked());
    CHECK(cooked.records().size() == 3);
    const std::optional<std::string> texture = cooked.cooked_path_of("textures/crate.png");
    REQUIRE(texture.has_value());
    CHECK(mount.exists(*texture));
}

TEST_CASE("cook: a project whose content holds no asset cooks into a manifest of none, loose or in an archive")
{
    for (const bool archive : {false, true})
    {
        CAPTURE(archive);
        tests::temporary_directory source;
        std::filesystem::create_directories(source.path() / "content");
        source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Empty"})");

        tests::temporary_directory output;
        assets::cook_report report;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            REQUIRE(
                assets::cook_project(source.path(), output.path(), &report, assets::cook_options{.archive = archive}));
        }
        CHECK(report.ok());
        CHECK(report.textures == 0);
        CHECK(report.models == 0);
        CHECK(report.copied == 0);

        const std::filesystem::path content = output.path() / (archive ? "content.apak" : "content");
        const nlohmann::json project = nlohmann::json::parse(tests::read_file(output.path() / "project.json"));
        CHECK(project["content_root"] == core::os::path_to_utf8(content.filename()));
        assets::asset_database cooked{content, false};
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            cooked.scan();
        }
        CHECK(cooked.cooked());
        CHECK(cooked.records().empty());
    }
}

TEST_CASE("cook: an asset that does not cook is reported, and the rest still cook")
{
    tests::temporary_directory source;
    source.write_file("broken.png", "not a png");
    source.write_file("scripts/ok.lua", "return {}");
    source.write_file("anims/hero.animgraph.json", "{}");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK_FALSE(report.ok());
    CHECK(report.failed == std::vector<std::string>{"broken.png"});
    CHECK(report.copied == 2);
    CHECK(std::filesystem::exists(output.path() / "scripts/ok.lua"));
    CHECK(std::filesystem::exists(output.path() / "anims/hero.animgraph.json"));
    CHECK(std::filesystem::exists(output.path() / assets::asset_manifest_name));

    assets::cook_report missing;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_FALSE(assets::cook_project(source.path() / "no_project.json", output.path(), &missing));
}

TEST_CASE("cook: a world with no HLOD distance, which draws no HLOD, gets none")
{
    tests::temporary_directory source;
    source.write_file("world/a.scene.json", R"({"format": "alphaengine.scene", "version": 3, "nodes": [
        {"id": 1, "name": "rock", "parent": null, "active": true, "components": [{"type": "mesh", "fields": {
            "mesh": "box:1x1x1:1x1x1:position_uv_normal_tangent"}}]}]})");
    source.write_file("world/row.world.json", R"({"format": "alphaengine.world", "version": 1, "cells": [
        {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}}]})");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.ok());
    CHECK(report.hlods == 0);
    CHECK_FALSE(std::filesystem::exists(output.path() / "world/row.hlod"));
}

TEST_CASE("cook: a world file is checked and copied, and one that is not a world is reported")
{
    tests::temporary_directory source;
    source.write_file("worlds/good.world.json",
                      R"({"format": "alphaengine.world", "version": 1, "cells": [
                          {"name": "a", "scene": "a.scene.json", "bounds": {"min": [0, 0, 0], "max": [1, 1, 1]}}]})");
    source.write_file("worlds/bad.world.json", R"({"format": "alphaengine.world", "version": 1})");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"worlds/bad.world.json"});
    CHECK(std::filesystem::exists(output.path() / "worlds/good.world.json"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "worlds/bad.world.json"));
}

TEST_CASE("cook: a world's cells get HLODs with fewer triangles than their meshes, loose or in an archive")
{
    tests::temporary_directory source;
    const std::string sphere =
        assets::mesh_generators::cache_key(assets::mesh_generators::sphere{.stacks = 16, .slices = 32});
    const auto mesh_node = [&sphere](int id, float x)
    {
        return R"({"id": )" + std::to_string(id) + R"(, "name": "rock", "parent": null, "active": true,
            "transform": {"position": [)" +
               std::to_string(x) + R"(, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
               sphere + R"(", "material": {"type": "standard", "fields": {"base_color": [0, 1, 0, 1]}}}}]})";
    };
    source.write_file("content/world/a.scene.json",
                      R"({"format": "alphaengine.scene", "version": 3, "nodes": [)" + mesh_node(1, 2.0f) + "," +
                          mesh_node(2, 6.0f) + "]}");
    source.write_file("content/world/b.scene.json", R"({"format": "alphaengine.scene", "version": 3, "nodes": []})");
    source.write_file("content/world/row.world.json", R"({"format": "alphaengine.world", "version": 1,
        "streaming": {"hlod_distance": 100}, "cells": [
        {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, -2, -2], "max": [10, 2, 2]}},
        {"name": "b", "scene": "world/b.scene.json", "bounds": {"min": [10, -2, -2], "max": [20, 2, 2]}}]})");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");
    const std::size_t source_triangles =
        2 * (assets::mesh_generators::generate_from_cache_key(sphere)->indices.size() / 3);

    std::optional<std::string> first_model;
    for (const bool archive : {false, true})
    {
        CAPTURE(archive);
        tests::temporary_directory output;
        assets::cook_report report;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            REQUIRE(
                assets::cook_project(source.path(), output.path(), &report, assets::cook_options{.archive = archive}));
        }
        REQUIRE(report.ok());
        CHECK(report.hlods == 1);

        // Whatever the cooked content is, the files are read through a mount of it, as the engine reads them.
        const std::filesystem::path content = output.path() / (archive ? "content.apak" : "content");
        std::unique_ptr<core::vfs_mount> mount;
        if (archive)
        {
            mount = std::make_unique<core::archive_mount>(content);
        }
        else
        {
            mount = std::make_unique<core::directory_mount>(content);
        }
        const auto read = [&mount](const std::string& path)
        {
            std::vector<std::byte> bytes;
            std::string error;
            INFO(path, ": ", error);
            REQUIRE(mount->read(path, bytes, error));
            return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
        };

        const std::optional<assets::world_layout> world = assets::parse_world_layout(read("world/row.world.json"));
        REQUIRE(world.has_value());
        CHECK(world->streaming.hlod_distance == doctest::Approx(100.0f));
        REQUIRE(world->cells.size() == 2);
        // The HLOD's files are named by a GUID, never by the cell's name.
        const std::string hlod = world->cells[0].hlod;
        REQUIRE(hlod.starts_with("world/row.hlod/"));
        REQUIRE(hlod.ends_with(".scene.json"));
        CHECK(hlod.find("/a.") == std::string::npos);
        CHECK(world->cells[1].hlod.empty());
        const std::string glb = hlod.substr(0, hlod.size() - std::string_view{".scene.json"}.size()) + ".glb";
        CHECK(read(hlod).find("gltf:" + glb + "#mesh0/prim0") != std::string::npos);

        // The manifest maps the HLOD's source path, which no file holds, to its cooked model.
        assets::asset_database cooked{content, false};
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            cooked.scan();
        }
        const std::optional<std::string> model = cooked.cooked_path_of(glb);
        REQUIRE(model.has_value());
        CHECK_FALSE(mount->exists(glb));
        const assets::gltf_document document =
            assets::read_cooked_model(read(*model), glb, [](const std::string&) { return std::nullopt; });
        REQUIRE(document.primitives.size() == 1);
        CHECK(document.primitives[0].geometry.indices.size() / 3 < source_triangles);
        CHECK(document.primitives[0].key.ends_with("#mesh0/prim0"));

        // Its material draws with its baked textures, which the manifest maps to cooked KTX2 files: the base
        // colour green, as the rocks are.
        const std::string stem = glb.substr(0, glb.size() - std::string_view{".glb"}.size());
        const nlohmann::json scene_file = nlohmann::json::parse(read(hlod));
        const nlohmann::json& material = scene_file["nodes"][0]["components"][0]["fields"]["material"]["fields"];
        CHECK(material["albedo_map"] == stem + ".base_color.png");
        CHECK(material["normal_map"] == stem + ".normal.png");
        CHECK(material["orm_map"] == stem + ".orm.png");
        for (const char* kind : {".base_color.png", ".normal.png", ".orm.png"})
        {
            CAPTURE(kind);
            const std::optional<std::string> texture = cooked.cooked_path_of(stem + kind);
            REQUIRE(texture.has_value());
            CHECK(texture->ends_with(".ktx2"));
            CHECK(mount->exists(*texture));
        }
        const std::string albedo = read(*cooked.cooked_path_of(stem + ".base_color.png"));
        const assets::decoded_texture decoded =
            assets::decode_texture_bytes(reinterpret_cast<const std::byte*>(albedo.data()),
                                         albedo.size(),
                                         "albedo.ktx2",
                                         assets::color_space::srgb,
                                         assets::compressed_format_support{});
        // The cooked texture holds its mip chain, RGBA8, every texel of its largest level green.
        REQUIRE(decoded.has_levels());
        REQUIRE(decoded.format == assets::texel_format::rgba8);
        const std::vector<std::byte>& level = decoded.levels.front();
        REQUIRE(level.size() == std::size_t{decoded.width} * decoded.height * 4);
        bool green = true;
        for (std::size_t at = 0; at < level.size(); at += 4)
        {
            green = green && std::to_integer<int>(level[at]) == 0 && std::to_integer<int>(level[at + 1]) == 255 &&
                    std::to_integer<int>(level[at + 2]) == 0;
        }
        CHECK(green);

        // Every cook of the same content names the same model.
        if (first_model)
        {
            CHECK(*first_model == *model);
        }
        first_model = model;
    }
}

namespace
{
    // An engine content root with metas: a font, a script the font-less game uses by GUID, a script that script
    // names by path, and an asset no game uses.
    void write_engine_content(const tests::temporary_directory& engine)
    {
        engine.write_file("fonts/DejaVuSans-ascii.ttf", "default face");
        engine.write_file("scripts/helper.lua", "return require_path('engine:/scripts/inner.lua')");
        engine.write_file("scripts/inner.lua", "return {}");
        engine.write_file("scripts/unused.lua", "return {}");
        assets::asset_database writer{engine.path()};
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        writer.scan();
    }

    std::vector<std::string> manifest_paths(const std::filesystem::path& content)
    {
        assets::asset_database cooked{content};
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
        std::vector<std::string> paths;
        for (const assets::asset_record& record : cooked.records())
        {
            paths.push_back(record.path);
        }
        return paths;
    }
} // namespace

TEST_CASE("cook: a game's cooked content carries the engine assets it uses and none of the others")
{
    tests::temporary_directory engine;
    write_engine_content(engine);
    assets::asset_database engine_database{engine.path(), false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        engine_database.scan();
    }
    const core::guid helper = engine_database.guid_of("scripts/helper.lua").value();

    tests::temporary_directory game;
    game.write_file("scenes/main.scene.json", R"({"script": {"guid": ")" + helper.to_string() + R"("}})");

    assets::cook_options options;
    options.engine_root = engine.path();
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    // The helper by its GUID, and the script it names by path; no font, since nothing makes a label.
    CHECK(report.engine_assets == std::vector<std::string>{"engine:/scripts/helper.lua", "engine:/scripts/inner.lua"});
    CHECK(std::filesystem::exists(output.path() / "engine/scripts/helper.lua"));
    CHECK(std::filesystem::exists(output.path() / "engine/scripts/inner.lua"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "engine/scripts/unused.lua"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "engine/fonts"));
    CHECK(manifest_paths(output.path()) == std::vector<std::string>{"engine:/scripts/helper.lua",
                                                                    "engine:/scripts/inner.lua",
                                                                    "scenes/main.scene.json"});
    // The engine's root is read through engine:/ from the cooked content alone, and keeps its GUIDs.
    core::vfs files;
    files.mount_directory(output.path());
    CHECK(files.exists("engine:/scripts/inner.lua"));
    assets::asset_database cooked{output.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    CHECK(cooked.guid_of("engine:/scripts/helper.lua") == helper);
}

TEST_CASE("cook: a UI document that names an engine font keeps it")
{
    tests::temporary_directory engine;
    write_engine_content(engine);
    tests::temporary_directory game;
    game.write_file("ui/hud.ui.json",
                    R"({"format": "alphaengine.ui", "version": 1, "widgets": [{"name": "score", "type": "label",
                        "font": "engine:/fonts/DejaVuSans-ascii.ttf"}]})");

    assets::cook_options options;
    options.engine_root = engine.path();
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    CHECK(report.engine_assets == std::vector<std::string>{"engine:/fonts/DejaVuSans-ascii.ttf"});
    CHECK(std::filesystem::exists(output.path() / "engine/fonts/DejaVuSans-ascii.ttf"));
}

TEST_CASE("cook: a script that makes a label keeps the default font, and a named engine asset is kept")
{
    tests::temporary_directory engine;
    write_engine_content(engine);
    tests::temporary_directory game;
    game.write_file("scripts/hud.lua", "self.node:add_label({ text = 'score' })");

    assets::cook_options options;
    options.engine_root = engine.path();
    options.engine_assets = {"engine:/scripts/unused.lua"};
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    CHECK(report.engine_assets ==
          std::vector<std::string>{"engine:/fonts/DejaVuSans-ascii.ttf", "engine:/scripts/unused.lua"});
    CHECK(std::filesystem::exists(output.path() / "engine/fonts/DejaVuSans-ascii.ttf"));

    // An engine asset the engine's content does not hold fails the cook.
    options.engine_assets = {"engine:/scripts/missing.lua"};
    tests::temporary_directory failed_output;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(game.path(), failed_output.path(), options);
    }
    CHECK(report.failed == std::vector<std::string>{"engine:/scripts/missing.lua"});
}

TEST_CASE("cook: a game's own engine/<path> overrides the engine asset in the cooked content")
{
    tests::temporary_directory engine;
    write_engine_content(engine);
    tests::temporary_directory game;
    game.write_file("scripts/hud.lua", "self.node:add_label({ text = 'score' })");
    game.write_file("engine/fonts/DejaVuSans-ascii.ttf", "the game's face");

    assets::cook_options options;
    options.engine_root = engine.path();
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    CHECK(tests::read_file(output.path() / "engine/fonts/DejaVuSans-ascii.ttf") == "the game's face");
    core::vfs files;
    files.mount_directory(output.path());
    std::string text;
    CHECK(files.read_text_file("engine:/fonts/DejaVuSans-ascii.ttf", text));
    CHECK(text == "the game's face");
}

TEST_CASE("cook: a project cooked with the engine's own content carries the default font for its labels")
{
    tests::temporary_directory source;
    source.write_file("content/scenes/main.scene.json", "{}");
    source.write_file("content/scripts/hud.lua", "self.node:add_label({ text = 'hello' })");
    source.write_file("project.json",
                      R"({"format": "alphaengine.project", "version": 1, "name": "Hello",
                          "startup_scene": "scenes/main.scene.json"})");
    assets::cook_options options;
    options.engine_root = std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "engine_content";
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report, options));
    }
    CHECK(report.engine_assets == std::vector<std::string>{std::string{assets::default_font_path}});
    CHECK(std::filesystem::exists(output.path() / "content/engine/fonts/DejaVuSans-ascii.ttf"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "content/engine/fonts/LICENSE.txt"));
}

namespace
{
    // A plugin's content (cmake/plugins.cmake): a text file, a script and the crate's texture, with the meta files a
    // plugin ships, written by a scan; the GUID of each asset by its path in @p guids.
    void write_plugin_content(const tests::temporary_directory& plugin,
                              std::vector<std::string>& paths,
                              std::vector<core::guid>& guids)
    {
        plugin.write_file("greeting.lua", "return 'hello from the plugin'");
        plugin.write_file("scripts/wave.lua", "return {}");
        std::filesystem::create_directories(plugin.path() / "textures");
        std::filesystem::copy_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" /
                                       "sample_content" / "textures" / "crate.png",
                                   plugin.path() / "textures" / "crate.png");
        assets::asset_database database{plugin.path(), true};
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            database.scan();
        }
        paths.clear();
        guids.clear();
        for (const assets::asset_record& record : database.records())
        {
            paths.push_back(record.path);
            guids.push_back(record.guid);
        }
    }
} // namespace

TEST_CASE("cook: a plugin's content is cooked whole under its name, keeping the GUIDs of its meta files")
{
    tests::temporary_directory plugin;
    std::vector<std::string> plugin_paths;
    std::vector<core::guid> plugin_guids;
    write_plugin_content(plugin, plugin_paths, plugin_guids);
    REQUIRE(plugin_paths.size() == 3);
    tests::temporary_directory game;
    game.write_file("scenes/main.scene.json", "{}");

    assets::cook_options options;
    options.plugin_roots.push_back(assets::cook_plugin_root{"greeter", plugin.path()});
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    // Every asset of the plugin's, though the game names none of them.
    CHECK(report.plugin_assets == std::vector<std::string>{"greeter:/greeting.lua",
                                                           "greeter:/scripts/wave.lua",
                                                           "greeter:/textures/crate.png"});
    CHECK(report.engine_assets.empty());
    CHECK(report.textures == 1);
    CHECK(tests::read_file(output.path() / "greeter/greeting.lua") == "return 'hello from the plugin'");
    CHECK(std::filesystem::exists(output.path() / "greeter/scripts/wave.lua"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "greeter/textures/crate.png"));

    // Read through greeter:/ from the cooked content alone, with the GUIDs the plugin's meta files give.
    core::vfs files;
    files.mount_directory(output.path());
    std::string text;
    CHECK(files.read_text_file("greeter:/greeting.lua", text));
    CHECK(text == "return 'hello from the plugin'");
    assets::asset_database cooked{output.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    for (std::size_t index = 0; index < plugin_paths.size(); ++index)
    {
        CAPTURE(plugin_paths[index]);
        CHECK(cooked.guid_of("greeter:/" + plugin_paths[index]) == plugin_guids[index]);
    }
    const assets::asset_record* texture = cooked.find("greeter:/textures/crate.png");
    REQUIRE(texture != nullptr);
    CHECK(std::filesystem::exists(output.path() / core::os::utf8_path(texture->cooked)));
    CHECK(texture->cooked.ends_with(".ktx2"));
}

TEST_CASE("cook: a game's own <plugin>/<path> overrides the plugin's asset in the cooked content")
{
    tests::temporary_directory plugin;
    std::vector<std::string> plugin_paths;
    std::vector<core::guid> plugin_guids;
    write_plugin_content(plugin, plugin_paths, plugin_guids);
    tests::temporary_directory game;
    game.write_file("greeter/greeting.lua", "return 'the game's greeting'");

    assets::cook_options options;
    options.plugin_roots.push_back(assets::cook_plugin_root{"greeter", plugin.path()});
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    CHECK(tests::read_file(output.path() / "greeter/greeting.lua") == "return 'the game's greeting'");
    core::vfs files;
    files.mount_directory(output.path());
    std::string text;
    CHECK(files.read_text_file("greeter:/greeting.lua", text));
    CHECK(text == "return 'the game's greeting'");
}

TEST_CASE("cook: a project's plugin_content is cooked with its content and left out of the cooked project")
{
    tests::temporary_directory plugin;
    std::vector<std::string> plugin_paths;
    std::vector<core::guid> plugin_guids;
    write_plugin_content(plugin, plugin_paths, plugin_guids);
    tests::temporary_directory source;
    source.write_file("content/scenes/main.scene.json", "{}");
    // Written as JSON, so a Windows path's backslashes are escaped.
    nlohmann::json project = {{"format", "alphaengine.project"},
                              {"version", 1},
                              {"name", "Greeted"},
                              {"startup_scene", "scenes/main.scene.json"}};
    project["plugin_content"] = {{"greeter", core::os::path_to_utf8(plugin.path())}};
    source.write_file("project.json", project.dump());
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report, {}));
    }
    CHECK(report.plugin_assets.size() == 3);
    CHECK(tests::read_file(output.path() / "content/greeter/greeting.lua") == "return 'hello from the plugin'");
    const nlohmann::json written = nlohmann::json::parse(tests::read_file(output.path() / "project.json"));
    CHECK_FALSE(written.contains("plugin_content"));
    CHECK(written.at("content_root") == "content");
}

TEST_CASE("cook: a model whose meta asks for lightmap UVs cooks with them, to the same bytes every time")
{
    tests::temporary_directory source;
    copy_crate_content(source.path() / "content");
    source.write_file("content/models/crate.gltf.meta",
                      R"({"format": "alphaengine.meta", "version": 1, "guid": ")" + core::guid::generate().to_string() +
                          R"(", "importer": "model", "settings": {"scale": 1.0, "lightmap": true}})");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Crate"})");

    std::vector<std::byte> cooked[2];
    for (std::vector<std::byte>& bytes : cooked)
    {
        tests::temporary_directory output;
        assets::cook_report report;
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            REQUIRE(assets::cook_project(source.path(), output.path(), &report));
        }
        CHECK(report.models == 1);
        CHECK(report.lightmapped_meshes == 1);
        assets::asset_database database{output.path() / "content"};
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::error};
            database.scan();
        }
        REQUIRE(core::os::read_file(output.path() / "content" / *database.cooked_path_of("models/crate.gltf"), bytes));
    }
    CHECK(cooked[0] == cooked[1]);

    const assets::gltf_document document = assets::read_cooked_model(
        as_text(cooked[0]), "models/crate.gltf", [](const std::string&) { return std::optional<assets::image>{}; });
    REQUIRE(document.primitives.size() == 1);
    const assets::mesh_data& geometry = document.primitives[0].geometry;
    CHECK(geometry.lightmap_uvs.size() == geometry.vertex_bytes.size() / geometry.vertex_stride);
    for (const core::math::vec2& uv : geometry.lightmap_uvs)
    {
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
    }
}

TEST_CASE("cook: a model meta whose lightmap settings are not usable fails the model")
{
    tests::temporary_directory source;
    copy_crate_content(source.path() / "content");
    source.write_file("content/models/crate.gltf.meta",
                      R"({"format": "alphaengine.meta", "version": 1, "guid": ")" + core::guid::generate().to_string() +
                          R"(", "importer": "model", "settings": {"lightmap": true, "lightmap_resolution": 0}})");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Crate"})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_FALSE(assets::cook_project(source.path(), output.path(), &report));
    }
    CHECK(report.failed == std::vector<std::string>{"models/crate.gltf"});
}

TEST_CASE("cook: a texture whose meta asks for a virtual texture cooks into its pages")
{
    tests::temporary_directory source;
    copy_crate_content(source.path() / "content");
    source.write_file(
        "content/textures/crate.png.meta",
        R"({"format": "alphaengine.meta", "version": 1, "guid": ")" + core::guid::generate().to_string() +
            R"(", "importer": "texture", "settings": {"virtual": true, "page_size": 32, "page_border": 2}})");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Crate"})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report));
    }
    CHECK(report.ok());
    CHECK(report.textures == 1);
    assets::asset_database database{output.path() / "content"};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
    }
    const std::optional<std::string> cooked = database.cooked_path_of("textures/crate.png");
    REQUIRE(cooked.has_value());
    CHECK(cooked->ends_with(".vtex"));
    std::vector<std::byte> bytes;
    REQUIRE(core::os::read_file(output.path() / "content" / *cooked, bytes));
    const std::optional<assets::virtual_texture_layout> layout =
        assets::read_virtual_texture_layout(bytes.data(), bytes.size());
    REQUIRE(layout.has_value());
    const assets::image png{core::os::path_to_utf8(source.path() / "content/textures/crate.png")};
    CHECK(layout->width == png.get_width());
    CHECK(layout->height == png.get_height());
    CHECK(layout->page_size == 32);
    CHECK(layout->border == 2);
    CHECK(bytes.size() == layout->file_size());
}

TEST_CASE("cook: a split scene ships joined into one file, and the engine assets its objects name are kept")
{
    tests::temporary_directory engine;
    write_engine_content(engine);
    assets::asset_database engine_database{engine.path(), false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        engine_database.scan();
    }
    const core::guid helper = engine_database.guid_of("scripts/helper.lua").value();

    tests::temporary_directory game;
    game.write_file("scenes/main.scene.json", R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    game.write_file("scenes/main.objects/0000000000000000000000000000000b.object.json",
                    R"({"format": "alphaengine.scene.object", "version": 4,
                        "guid": "0000000000000000000000000000000b", "order": 1,
                        "nodes": [{"id": 1, "name": "second", "parent": null}]})");
    game.write_file("scenes/main.objects/0000000000000000000000000000000a.object.json",
                    R"({"format": "alphaengine.scene.object", "version": 4,
                        "guid": "0000000000000000000000000000000a", "order": 0.5,
                        "nodes": [{"id": 1, "name": "first", "parent": null},
                                  {"id": 2, "name": "child", "parent": 1,
                                   "components": [{"script": {"guid": ")" +
                        helper.to_string() + R"("}}]}]})");

    assets::cook_options options;
    options.engine_root = engine.path();
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(game.path(), output.path(), options);
    }
    CHECK(report.ok());
    CHECK(report.engine_assets == std::vector<std::string>{"engine:/scripts/helper.lua", "engine:/scripts/inner.lua"});
    // The object files get no meta and no manifest record, and the cooked build has none.
    CHECK_FALSE(
        std::filesystem::exists(game.path() / "scenes/main.objects/0000000000000000000000000000000a.object.json.meta"));
    CHECK(manifest_paths(output.path()) == std::vector<std::string>{"engine:/scripts/helper.lua",
                                                                    "engine:/scripts/inner.lua",
                                                                    "scenes/main.scene.json"});
    CHECK_FALSE(std::filesystem::exists(output.path() / "scenes/main.objects"));

    // The cooked scene is the whole form: the objects in order, ids renumbered, no object keys.
    const nlohmann::json cooked = nlohmann::json::parse(tests::read_file(output.path() / "scenes/main.scene.json"));
    CHECK_FALSE(cooked.contains("layout"));
    REQUIRE(cooked["nodes"].size() == 3);
    CHECK(cooked["nodes"][0]["name"] == "first");
    CHECK(cooked["nodes"][1]["name"] == "child");
    CHECK(cooked["nodes"][1]["parent"] == cooked["nodes"][0]["id"]);
    CHECK(cooked["nodes"][2]["name"] == "second");
    CHECK(cooked["nodes"][2]["id"] == 3);
    CHECK_FALSE(cooked["nodes"][0].contains("guid"));
    CHECK_FALSE(cooked["nodes"][0].contains("order"));
}

namespace
{
    // Every regular file under @p root by its path relative to it, with its bytes.
    std::map<std::string, std::string> files_under(const std::filesystem::path& root)
    {
        std::map<std::string, std::string> files;
        for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator{root})
        {
            if (entry.is_regular_file())
            {
                files.emplace(core::os::generic_path_to_utf8(entry.path().lexically_relative(root)),
                              tests::read_file(entry.path()));
            }
        }
        return files;
    }
} // namespace

TEST_CASE("cook: two copies of a project at different paths, one asset at a time and eight at once, cook to the "
          "same bytes, loose and archived")
{
    // The fixture gives every kind of output the cook writes, with a meta beside every asset, so it cooks frozen.
    const std::filesystem::path fixture =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "cook_determinism";
    REQUIRE(std::filesystem::is_directory(fixture));
    tests::temporary_directory first;
    tests::temporary_directory second;
    const std::filesystem::path original = first.path() / "game";
    // The second copy is deeper, under another name, so a path that reached the output would show.
    const std::filesystem::path copy = second.path() / "elsewhere" / "checkout";
    for (const std::filesystem::path& target : {original, copy})
    {
        std::filesystem::create_directories(target);
        std::filesystem::copy(fixture, target, std::filesystem::copy_options::recursive);
    }

    for (const bool archive : {false, true})
    {
        CAPTURE(archive);
        tests::temporary_directory outputs;
        std::map<std::string, std::string> cooked[2];
        int index = 0;
        for (const std::filesystem::path& project : {original, copy})
        {
            const std::filesystem::path output = outputs.path() / (index == 0 ? "a" : "b/deeper");
            assets::cook_report report;
            {
                const tests::scoped_log_level quiet{core::logging::verbosity::error};
                // The first copy is cooked one unit at a time, the second eight at once.
                REQUIRE(assets::cook_project(
                    project,
                    output,
                    &report,
                    assets::cook_options{.archive = archive, .frozen = true, .jobs = index == 0 ? 1u : 8u}));
            }
            REQUIRE(report.ok());
            // Every kind of output the cook writes is among them.
            CHECK(report.textures == 2);
            CHECK(report.models == 4);
            CHECK(report.string_tables == 1);
            CHECK(report.motion_databases == 1);
            CHECK(report.animation_textures == 2);
            CHECK(report.fractures == 1);
            CHECK(report.hlods == 1);
            CHECK(report.copied > 0);
            CHECK(report.audio == (alpha::config::audio ? 2u : 0u));
            CHECK(report.navmeshes == (alpha::config::physics ? 1u : 0u));
            cooked[index++] = files_under(output);
        }
        if (!archive)
        {
            // The dense model cooked with its clusters' pages.
            assets::asset_database database{outputs.path() / "a" / "content"};
            {
                const tests::scoped_log_level quiet{core::logging::verbosity::error};
                database.scan();
            }
            const std::optional<std::string> model = database.cooked_path_of("models/dense.gltf");
            REQUIRE(model.has_value());
            std::vector<std::byte> bytes;
            REQUIRE(core::os::read_file(outputs.path() / "a" / "content" / *model, bytes));
            const std::optional<uint64_t> pages = assets::cooked_model_page_section(bytes);
            REQUIRE(pages.has_value());
            CHECK(*pages < bytes.size());

            // The motion database cooked into the table its model builds, mirrored.
            const std::optional<std::string> motion = database.cooked_path_of("animation/figure.motiondb.json");
            REQUIRE(motion.has_value());
            REQUIRE(core::os::read_file(outputs.path() / "a" / "content" / *motion, bytes));
            std::string error;
            const std::optional<assets::motion_database> table = assets::read_motion_database(bytes, &error);
            INFO(error);
            REQUIRE(table.has_value());
            CHECK(table->clips.size() == 2);
            CHECK(table->frame_count() > 0);
        }
        CHECK(cooked[0].contains("project.json"));
        CHECK(cooked[0].contains(archive ? "content.apak" : "content/asset_manifest.json"));
        CHECK(cooked[0].size() == cooked[1].size());
        for (const auto& [path, bytes] : cooked[0])
        {
            CAPTURE(path);
            const auto other = cooked[1].find(path);
            REQUIRE(other != cooked[1].end());
            CHECK(other->second.size() == bytes.size());
            CHECK(other->second == bytes);
        }
    }
}

namespace
{
    // Stands in for a build coordinator's workers: makes every unit into the cache from copies of its files laid out
    // under another root, as a worker does from the shared store.
    struct copying_distributor final : assets::cook_distributor
    {
        copying_distributor(std::filesystem::path elsewhere, assets::derived_data_cache& store)
            : root{std::move(elsewhere)}, cache{store}
        {
        }

        void distribute(const std::vector<assets::remote_cook_unit>& remote,
                        const std::function<void(std::size_t)>&) override
        {
            units = remote.size();
            for (const assets::remote_cook_unit& unit : remote)
            {
                importers.insert(unit.record.importer);
                for (const auto& [path, file] : unit.files)
                {
                    const std::filesystem::path copy = root / path;
                    std::filesystem::create_directories(copy.parent_path());
                    std::filesystem::copy_file(file, copy, std::filesystem::copy_options::overwrite_existing);
                }
                std::string error;
                if (assets::cook_into_cache(root, unit.record, cache, &error))
                {
                    ++made;
                }
                else
                {
                    errors.push_back(unit.record.path + ": " + error);
                }
            }
        }

        std::filesystem::path root;
        assets::derived_data_cache& cache;
        std::size_t units{0};
        std::size_t made{0};
        std::set<std::string> importers;
        std::vector<std::string> errors;
    };
} // namespace

TEST_CASE("cook: units another machine cooks into the cache from copies of their files make the cook take them from "
          "it, to the same bytes")
{
    const std::filesystem::path fixture =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "cook_determinism";
    tests::temporary_directory scratch;
    const std::filesystem::path project = scratch.path() / "game";
    std::filesystem::create_directories(project);
    std::filesystem::copy(fixture, project, std::filesystem::copy_options::recursive);

    assets::cook_report alone;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(project, scratch.path() / "alone", &alone, assets::cook_options{.frozen = true}));
    }

    assets::derived_data_cache cache{scratch.path() / "ddc"};
    copying_distributor workers{scratch.path() / "worker", cache};
    assets::cook_report distributed;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(project,
                                     scratch.path() / "distributed",
                                     &distributed,
                                     assets::cook_options{.frozen = true, .cache = &cache, .distributor = &workers}));
    }
    INFO(workers.errors.size());
    CHECK(workers.errors.empty());
    // The textures, the models and the fracture, and the encoded clips with the engine's audio.
    CHECK(workers.units == alone.textures + alone.models + alone.fractures + alone.audio);
    CHECK(workers.importers.contains("texture"));
    CHECK(workers.importers.contains("model"));
    CHECK(workers.made == workers.units);
    // Every unit the workers made is a hit; what no worker can make (the motion database, the navigation mesh, ...)
    // cooks here.
    CHECK(distributed.cache_hits == workers.units);
    CHECK(distributed.textures == alone.textures);
    CHECK(distributed.models == alone.models);

    const std::map<std::string, std::string> expected = files_under(scratch.path() / "alone");
    const std::map<std::string, std::string> actual = files_under(scratch.path() / "distributed");
    CHECK(actual.size() == expected.size());
    for (const auto& [path, bytes] : expected)
    {
        CAPTURE(path);
        const auto other = actual.find(path);
        REQUIRE(other != actual.end());
        CHECK(other->second == bytes);
    }
}

TEST_CASE("cook: a frozen cook writes no meta, and fails naming a source without one or with a stale one")
{
    tests::temporary_directory source;
    const std::filesystem::path fixture =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "cook_determinism";
    std::filesystem::copy(fixture, source.path(), std::filesystem::copy_options::recursive);
    const std::filesystem::path content = source.path() / "content";
    const auto cook = [&](bool frozen)
    {
        tests::temporary_directory output;
        assets::cook_report report;
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        const bool ok =
            assets::cook_project(source.path(), output.path(), &report, assets::cook_options{.frozen = frozen});
        return std::make_pair(ok, report.failed);
    };

    // A source with no meta: frozen, the cook fails naming it and writes none.
    std::filesystem::remove(content / "scripts/notes.lua.meta");
    auto [ok, failed] = cook(true);
    CHECK_FALSE(ok);
    CHECK(failed == std::vector<std::string>{"scripts/notes.lua"});
    CHECK_FALSE(std::filesystem::exists(content / "scripts/notes.lua.meta"));

    // A source changed since its meta was written: its source_hash is stale.
    std::filesystem::copy_file(fixture / "content/scripts/notes.lua.meta", content / "scripts/notes.lua.meta");
    const std::string before = tests::read_file(content / "textures/crate.png.meta");
    {
        const std::string changed = "-- changed\nreturn {}\n";
        REQUIRE(core::os::write_file(content / "scripts/notes.lua", changed.data(), changed.size()));
    }
    std::tie(ok, failed) = cook(true);
    CHECK_FALSE(ok);
    CHECK(failed == std::vector<std::string>{"scripts/notes.lua"});
    CHECK(tests::read_file(content / "scripts/notes.lua.meta") ==
          tests::read_file(fixture / "content/scripts/notes.lua.meta"));

    // Not frozen, the cook refreshes the meta and cooks; frozen again, it cooks as it is.
    std::tie(ok, failed) = cook(false);
    CHECK(ok);
    CHECK(tests::read_file(content / "scripts/notes.lua.meta") !=
          tests::read_file(fixture / "content/scripts/notes.lua.meta"));
    std::tie(ok, failed) = cook(true);
    CHECK(ok);
    CHECK(failed.empty());
    CHECK(tests::read_file(content / "textures/crate.png.meta") == before);
}

TEST_CASE("cook: a warm derived data cache, local or shared, cooks with no misses to the same bytes")
{
    const std::filesystem::path fixture =
        std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "cook_determinism";
    tests::temporary_directory source;
    std::filesystem::copy(fixture, source.path(), std::filesystem::copy_options::recursive);
    tests::temporary_directory stores;
    tests::temporary_directory outputs;
    const auto cook = [&](assets::derived_data_cache* cache, const std::string& name)
    {
        assets::cook_report report;
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(
            source.path(), outputs.path() / name, &report, assets::cook_options{.frozen = true, .cache = cache}));
        REQUIRE(report.ok());
        return report;
    };

    // Without a cache, the reference; then a cold cache misses every processed asset and stores it.
    const assets::cook_report plain = cook(nullptr, "plain");
    CHECK(plain.cache_hits + plain.cache_misses == 0);
    assets::derived_data_cache first{stores.path() / "local", stores.path() / "shared"};
    const assets::cook_report cold = cook(&first, "cold");
    CHECK(cold.cache_hits == 0);
    CHECK(cold.cache_misses > 0);
    CHECK(cold.lightmapped_meshes == plain.lightmapped_meshes);

    // Warm: no misses, the same bytes, the same counts.
    const assets::cook_report warm = cook(&first, "warm");
    CHECK(warm.cache_misses == 0);
    CHECK(warm.cache_hits == cold.cache_misses);
    CHECK(warm.lightmapped_meshes == plain.lightmapped_meshes);
    CHECK(warm.textures == plain.textures);

    // Another machine: an empty local store and the warm shared folder.
    assets::derived_data_cache second{stores.path() / "other-local", stores.path() / "shared"};
    const assets::cook_report shared = cook(&second, "shared");
    CHECK(shared.cache_misses == 0);
    // Each world cell's HLOD is taken whole too, from two entries: the files it read and the files it gave.
    CHECK(shared.hlods_reused == shared.hlods);
    CHECK(second.shared_hits() == cold.cache_misses + 2 * shared.hlods_reused);

    const std::map<std::string, std::string> reference = files_under(outputs.path() / "plain");
    for (const char* name : {"cold", "warm", "shared"})
    {
        CAPTURE(name);
        CHECK(files_under(outputs.path() / name) == reference);
    }

    // A changed import setting misses for that asset alone.
    {
        assets::asset_database database{source.path() / "content"};
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
        std::string error;
        REQUIRE(database.set_import_settings(
            "textures/crate.png", nlohmann::json{{"color_space", "linear"}, {"mipmaps", true}}, error));
    }
    const assets::cook_report changed = cook(&first, "changed");
    CHECK(changed.cache_misses == 1);
}

TEST_CASE("cook: a world edited as one is partitioned into cells by what its objects draw")
{
    tests::temporary_directory source;
    source.write_file("world/objects.scene.json",
                      R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    // The crate's root is at the origin; the mesh it draws, on a child, is 16 m along x, in the props grid's second
    // cell. The sky is always loaded.
    source.write_file("world/objects.objects/abcdef00000000000000000000000001.object.json",
                      R"({"format": "alphaengine.scene.object", "version": 4,
        "guid": "abcdef00000000000000000000000001", "order": 1, "nodes": [
        {"id": 1, "name": "crate", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "world_object", "fields": {"grid": "props"}}]},
        {"id": 2, "name": "crate_mesh", "parent": 1, "active": true,
         "transform": {"position": [16, 2, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "mesh", "fields": {"mesh": "box:1x1x1:1x1x1:position_uv_normal_tangent"}}]}]})");
    source.write_file("world/objects.objects/abcdef00000000000000000000000002.object.json",
                      R"({"format": "alphaengine.scene.object", "version": 4,
        "guid": "abcdef00000000000000000000000002", "order": 2, "nodes": [
        {"id": 1, "name": "sky", "parent": null, "active": true,
         "components": [{"type": "world_object", "fields": {"always_loaded": true}}]}]})");
    source.write_file("world/main.world.json", R"({"format": "alphaengine.world", "version": 2,
        "objects": "world/objects.scene.json",
        "grids": [{"name": "buildings", "cell_size": 100}, {"name": "props", "cell_size": 10}], "cells": []})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.ok());
    std::string error;
    const std::optional<assets::world_layout> layout =
        assets::parse_world_layout(tests::read_file(output.path() / "world/main.world.json"), &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    REQUIRE(layout->cells.size() == 1);
    CHECK(layout->cells[0].name == "props_1_0");
    CHECK(layout->cells[0].scene == "world/main.partition/props_1_0.scene.json");
    CHECK(layout->persistent_level == "world/main.partition/persistent_level.scene.json");
    const std::string cell = tests::read_file(output.path() / "world/main.partition/props_1_0.scene.json");
    CHECK(cell.find("crate_mesh") != std::string::npos);
    CHECK_FALSE(assets::is_split_scene(cell));
    CHECK(tests::read_file(output.path() / "world/main.partition/persistent_level.scene.json").find("sky") !=
          std::string::npos);
}

TEST_CASE("cook: a world's streamed terrain is cut into a tile per cell, each with its maps and an HLOD")
{
    tests::temporary_directory source;
    assets::heightmap heights;
    heights.resolution = 9;
    for (uint32_t i = 0; i < 81; ++i)
    {
        heights.samples.push_back(static_cast<uint16_t>(20000 + (i % 9) * 1000));
    }
    const std::vector<std::byte> height_bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
    source.write_file("terrain/ground.r16",
                      std::string{reinterpret_cast<const char*>(height_bytes.data()), height_bytes.size()});
    source.write_file("world/objects.scene.json",
                      R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    // A 20 m terrain centred on (10, 10), on a grid of 10 m cells.
    source.write_file("world/objects.objects/abcdef00000000000000000000000001.object.json",
                      R"({"format": "alphaengine.scene.object", "version": 4,
        "guid": "abcdef00000000000000000000000001", "order": 1, "nodes": [
        {"id": 1, "name": "ground", "parent": null, "active": true,
         "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "world_object", "fields": {}},
                        {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                       "height_scale": 8}}]}]})");
    source.write_file("world/main.world.json", R"({"format": "alphaengine.world", "version": 2,
        "objects": "world/objects.scene.json", "streaming": {"hlod_distance": 100},
        "grids": [{"name": "main", "cell_size": 10}], "cells": []})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.ok());
    std::string error;
    const std::optional<assets::world_layout> layout =
        assets::parse_world_layout(tests::read_file(output.path() / "world/main.world.json"), &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    REQUIRE(layout->cells.size() == 4);
    for (const assets::world_cell& cell : layout->cells)
    {
        CAPTURE(cell.name);
        const nlohmann::json scene = nlohmann::json::parse(tests::read_file(output.path() / cell.scene));
        const nlohmann::json& fields = scene["nodes"][0]["components"][1]["fields"];
        const std::string tile_map = fields["heightmap"].get<std::string>();
        CHECK(tile_map.starts_with("world/main.partition/streamed/"));
        CHECK(std::filesystem::is_regular_file(output.path() / tile_map));
        CHECK(fields["apron"].get<bool>());
        // Each tile, read from the cook's own output, gives its cell an HLOD.
        CHECK_FALSE(cell.hlod.empty());
    }
}

TEST_CASE("cook: a world's streamed foliage layer is split into a file of plants per cell, each plant in one")
{
    tests::temporary_directory source;
    std::vector<assets::foliage_instance> plants;
    for (int i = 0; i < 40; ++i)
    {
        plants.push_back(assets::foliage_instance{
            .position = core::math::vec3{0.75f * static_cast<float>(i), 3.0f + 0.5f * static_cast<float>(i % 7), 0.0f},
            .type = 0});
    }
    const std::vector<std::byte> plant_bytes = assets::encode_foliage(plants);
    source.write_file("foliage/grove.foliage",
                      std::string{reinterpret_cast<const char*>(plant_bytes.data()), plant_bytes.size()});
    source.write_file("foliage/grove.foliage.json", R"({"format": "alphaengine.foliage_layer", "version": 1,
        "types": [{"name": "grass", "levels": [{"mesh": "quad:1x1"}]}]})");
    source.write_file("world/objects.scene.json",
                      R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    source.write_file("world/objects.objects/abcdef00000000000000000000000001.object.json",
                      R"({"format": "alphaengine.scene.object", "version": 4,
        "guid": "abcdef00000000000000000000000001", "order": 1, "nodes": [
        {"id": 1, "name": "grove", "parent": null, "active": true,
         "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "world_object", "fields": {}},
                        {"type": "foliage", "fields": {"layer": "foliage/grove.foliage.json",
                                                       "instances": "foliage/grove.foliage"}}]}]})");
    source.write_file("world/main.world.json", R"({"format": "alphaengine.world", "version": 2,
        "objects": "world/objects.scene.json", "grids": [{"name": "main", "cell_size": 10}], "cells": []})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.ok());
    std::string error;
    const std::optional<assets::world_layout> layout =
        assets::parse_world_layout(tests::read_file(output.path() / "world/main.world.json"), &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    // Plants from x = 0 to 29.25: three cells along X.
    REQUIRE(layout->cells.size() == 3);
    std::size_t total = 0;
    for (const assets::world_cell& cell : layout->cells)
    {
        CAPTURE(cell.name);
        const nlohmann::json scene = nlohmann::json::parse(tests::read_file(output.path() / cell.scene));
        const std::string file = scene["nodes"][0]["components"][1]["fields"]["instances"].get<std::string>();
        CHECK(file.starts_with("world/main.partition/streamed/"));
        const std::string bytes = tests::read_file(output.path() / file);
        std::string reason;
        const std::optional<std::vector<assets::foliage_instance>> held =
            assets::decode_foliage(std::span{reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()}, reason);
        REQUIRE(held.has_value());
        total += held->size();
    }
    CHECK(total == plants.size());
}

TEST_CASE("cook: a world's editor-only data layers, and their objects, are left out of the cooked world")
{
    tests::temporary_directory source;
    source.write_file("world/objects.scene.json",
                      R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    const auto write_object = [&source](int index, const std::string& name, const std::string& layers)
    {
        const std::string guid = "abcdef0000000000000000000000000" + std::to_string(index);
        source.write_file("world/objects.objects/" + guid + ".object.json",
                          R"({"format": "alphaengine.scene.object", "version": 4, "guid": ")" + guid +
                              R"(", "order": )" + std::to_string(index) + R"(, "nodes": [
            {"id": 1, "name": ")" +
                              name + R"(", "parent": null, "active": true,
             "transform": {"position": [)" +
                              std::to_string(index * 10 + 5) +
                              R"(, 5, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
             "components": [{"type": "world_object", "fields": {"data_layers": ")" +
                              layers + R"("}}]}]})");
    };
    write_object(1, "lamp", "night");
    write_object(2, "greybox", "blockout");
    write_object(3, "marker", "night, blockout");
    source.write_file("world/main.world.json", R"({"format": "alphaengine.world", "version": 2,
        "objects": "world/objects.scene.json", "grids": [{"name": "main", "cell_size": 10}],
        "data_layers": [{"name": "night", "initial_state": "unloaded"}, {"name": "blockout", "editor_only": true}],
        "cells": []})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.ok());
    std::string error;
    const std::optional<assets::world_layout> layout =
        assets::parse_world_layout(tests::read_file(output.path() / "world/main.world.json"), &error);
    REQUIRE_MESSAGE(layout.has_value(), error);
    REQUIRE(layout->data_layers.size() == 1);
    CHECK(layout->data_layers[0].name == "night");
    // The greybox's and the marker's cells hold nothing that ships, so they go; the lamp's keeps its part.
    REQUIRE(layout->cells.size() == 1);
    CHECK(layout->cells[0].name == "main_1_0");
    CHECK(layout->cells[0].scene.empty());
    REQUIRE(layout->cells[0].parts.size() == 1);
    CHECK(layout->cells[0].parts[0].scene == "world/main.partition/main_1_0__night.scene.json");
    CHECK(tests::read_file(output.path() / "world/main.partition/main_1_0__night.scene.json").find("lamp") !=
          std::string::npos);
    CHECK_FALSE(std::filesystem::exists(output.path() / "world/main.partition/main_2_0__blockout.scene.json"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "world/main.partition/main_3_0__night+blockout.scene.json"));

    // A world already partitioned loses its editor-only parts the same way.
    assets::world_layout split;
    split.data_layers = {{.name = "blockout", .editor_only = true}};
    split.cells = {{.name = "a", .scene = "a.scene.json", .parts = {{"blockout", "a__blockout.scene.json"}}},
                   {.name = "b", .parts = {{"blockout", "b__blockout.scene.json"}}}};
    assets::strip_editor_only_layers(split);
    CHECK(split.data_layers.empty());
    REQUIRE(split.cells.size() == 1);
    CHECK(split.cells[0].parts.empty());
}

TEST_CASE("cook: two coarser HLOD levels cover negative squares, odd edges and cells sharing a square")
{
    tests::temporary_directory source;
    const std::string box = assets::mesh_generators::cache_key(assets::mesh_generators::box{});
    // A row of five 10 m cells from x = -20, and a hand-placed cell whose box centre lies in cell (0, 0)'s square.
    struct placed
    {
        std::string name;
        int min_x;
        int max_x;
        int min_y;
        int max_y;
    };
    std::vector<placed> placements;
    for (int x = -2; x <= 2; ++x)
    {
        placements.push_back({"c" + std::to_string(x + 2), x * 10, x * 10 + 10, 0, 10});
    }
    placements.push_back({"extra", 2, 8, 2, 8});
    std::string cells;
    for (const placed& cell : placements)
    {
        source.write_file("content/world/" + cell.name + ".scene.json",
                          R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1, "name": "box",
            "parent": null, "active": true, "transform": {"position": [)" +
                              std::to_string((cell.min_x + cell.max_x) / 2) + ", " +
                              std::to_string((cell.min_y + cell.max_y) / 2) +
                              R"(, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
                              box + R"("}}]}]})");
        nlohmann::json entry = {
            {"name", cell.name},
            {"scene", "world/" + cell.name + ".scene.json"},
            {"bounds", {{"min", {cell.min_x, cell.min_y, 0}}, {"max", {cell.max_x, cell.max_y, 10}}}}};
        cells += (cells.empty() ? "" : ",") + entry.dump();
    }
    source.write_file("content/world/row.world.json",
                      R"({"format": "alphaengine.world", "version": 2,
        "streaming": {"hlod_distance": 50, "hlod_levels": [200, 400]},
        "grids": [{"name": "main", "cell_size": 10}], "cells": [)" +
                          cells + "]}");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report));
    }
    REQUIRE(report.ok());
    std::string error;
    const std::optional<assets::world_layout> world =
        assets::parse_world_layout(tests::read_file(output.path() / "content/world/row.world.json"), &error);
    REQUIRE_MESSAGE(world.has_value(), error);
    // Level 1: squares -1 (c0, c1), 0 (c2, c3 and the extra cell) and 1 (c4 alone, at the odd edge).
    // Level 2: squares -1 (the first) and 0 (the other two).
    const auto node_of = [&world](std::uint32_t level, const std::string& cell) -> const assets::world_hlod_node*
    {
        for (const assets::world_hlod_node& node : world->hlod_nodes)
        {
            if (node.level == level && std::find(node.cells.begin(), node.cells.end(), cell) != node.cells.end())
            {
                return &node;
            }
        }
        return nullptr;
    };
    CHECK(std::count_if(world->hlod_nodes.begin(),
                        world->hlod_nodes.end(),
                        [](const assets::world_hlod_node& node) { return node.level == 1; }) == 3);
    CHECK(std::count_if(world->hlod_nodes.begin(),
                        world->hlod_nodes.end(),
                        [](const assets::world_hlod_node& node) { return node.level == 2; }) == 2);
    CHECK(report.hlods == 6 + 5);
    for (const placed& cell : placements)
    {
        CAPTURE(cell.name);
        CHECK(node_of(1, cell.name) != nullptr);
        CHECK(node_of(2, cell.name) != nullptr);
    }
    REQUIRE(node_of(1, "extra") != nullptr);
    CHECK(node_of(1, "extra") == node_of(1, "c2"));
    CHECK(node_of(1, "extra")->cells.size() == 3);
    REQUIRE(node_of(1, "c4") != nullptr);
    CHECK(node_of(1, "c4")->cells == std::vector<std::string>{"c4"});
    REQUIRE(node_of(2, "c0") != nullptr);
    CHECK(node_of(2, "c0")->min.x == doctest::Approx(-20.0));
    CHECK(node_of(2, "c0")->cells.size() == 2);
    CHECK(node_of(2, "c4")->cells.size() == 4);
}

TEST_CASE("cook: a world's coarser HLOD level gets a node over each square of 2 x 2 cells, built from their HLODs")
{
    tests::temporary_directory source;
    const std::string box = assets::mesh_generators::cache_key(assets::mesh_generators::box{});
    std::string cells;
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            const std::string name = "c" + std::to_string(x) + std::to_string(y);
            source.write_file("content/world/" + name + ".scene.json",
                              R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1, "name": "box",
                "parent": null, "active": true, "transform": {"position": [)" +
                                  std::to_string(x * 10 + 5) + ", " + std::to_string(y * 10 + 5) +
                                  R"(, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
                "components": [{"type": "mesh", "fields": {"mesh": ")" +
                                  box + R"("}}]}]})");
            const auto number = [](int value) { return std::to_string(value); };
            for (const std::string& piece : {std::string{cells.empty() ? "" : ","},
                                             std::string{R"({"name": ")"},
                                             name,
                                             std::string{R"(", "scene": "world/)"},
                                             name,
                                             std::string{R"(.scene.json", "bounds": {"min": [)"},
                                             number(x * 10),
                                             std::string{", "},
                                             number(y * 10),
                                             std::string{R"(, 0], "max": [)"},
                                             number(x * 10 + 10),
                                             std::string{", "},
                                             number(y * 10 + 10),
                                             std::string{", 10]}}"}})
            {
                cells += piece;
            }
        }
    }
    source.write_file("content/world/square.world.json",
                      R"({"format": "alphaengine.world", "version": 2,
        "streaming": {"hlod_distance": 50, "hlod_levels": [200]},
        "grids": [{"name": "main", "cell_size": 10}], "cells": [)" +
                          cells + "]}");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output.path(), &report));
    }
    REQUIRE(report.ok());
    // Four cells' HLODs and the node over them.
    CHECK(report.hlods == 5);
    std::string error;
    const std::optional<assets::world_layout> world =
        assets::parse_world_layout(tests::read_file(output.path() / "content/world/square.world.json"), &error);
    REQUIRE_MESSAGE(world.has_value(), error);
    REQUIRE(world->hlod_nodes.size() == 1);
    const assets::world_hlod_node& node = world->hlod_nodes[0];
    CHECK(node.level == 1);
    CHECK(node.grid == "main");
    CHECK(node.cells.size() == 4);
    CHECK(node.min.x == doctest::Approx(0.0));
    CHECK(node.max.x == doctest::Approx(20.0));
    CHECK(node.max.y == doctest::Approx(20.0));
    CHECK(std::filesystem::exists(output.path() / "content" / node.hlod));
    for (const assets::world_cell& cell : world->cells)
    {
        CHECK_FALSE(cell.hlod.empty());
        CHECK(cell.hlod != node.hlod);
    }
}

TEST_CASE("cook: a coarser HLOD level is taken from the cache while what it covers is unchanged, and built again with "
          "every level above a cell that changed")
{
    tests::temporary_directory source;
    const std::string box = assets::mesh_generators::cache_key(assets::mesh_generators::box{});
    // A row of four 10 m cells: two level 1 nodes over two cells each, one level 2 node over all four.
    const auto write_cell = [&](int index, double offset)
    {
        source.write_file("content/world/c" + std::to_string(index) + ".scene.json",
                          R"({"format": "alphaengine.scene", "version": 3, "nodes": [{"id": 1, "name": "box",
            "parent": null, "active": true, "transform": {"position": [)" +
                              std::to_string(index * 10 + 5 + offset) +
                              R"(, 5, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
                              box + R"("}}]}]})");
    };
    std::string cells;
    for (int index = 0; index < 4; ++index)
    {
        write_cell(index, 0.0);
        const nlohmann::json entry = {{"name", "c" + std::to_string(index)},
                                      {"scene", "world/c" + std::to_string(index) + ".scene.json"},
                                      {"bounds", {{"min", {index * 10, 0, 0}}, {"max", {index * 10 + 10, 10, 10}}}}};
        cells += (cells.empty() ? "" : ",") + entry.dump();
    }
    source.write_file("content/world/row.world.json",
                      R"({"format": "alphaengine.world", "version": 2,
        "streaming": {"hlod_distance": 50, "hlod_levels": [200, 400]},
        "grids": [{"name": "main", "cell_size": 10}], "cells": [)" +
                          cells + "]}");
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");

    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    const auto cook = [&](const std::string& name)
    {
        assets::cook_report report;
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(
            assets::cook_project(source.path(), scratch.path() / name, &report, assets::cook_options{.cache = &cache}));
        REQUIRE(report.ok());
        return report;
    };
    const assets::cook_report first = cook("first");
    CHECK(first.hlods == 4 + 2 + 1);
    CHECK(first.hlods_reused == 0);
    const assets::cook_report again = cook("again");
    CHECK(again.hlods == 7);
    CHECK(again.hlods_reused == 7);
    CHECK(files_under(scratch.path() / "again") == files_under(scratch.path() / "first"));

    // The first cell's box moves: it, the level 1 node over it and the level 2 node are built again, the other three
    // cells and the other level 1 node are taken.
    write_cell(0, 2.0);
    const assets::cook_report moved = cook("moved");
    CHECK(moved.hlods == 7);
    CHECK(moved.hlods_reused == 3 + 1);
    CHECK(files_under(scratch.path() / "moved") != files_under(scratch.path() / "first"));
    CHECK(cook("moved_again").hlods_reused == 7);

    // Moved back, every level is the one cooked first, taken whole from the cache.
    write_cell(0, 0.0);
    const assets::cook_report back = cook("back");
    CHECK(back.hlods == 7);
    CHECK(back.hlods_reused == 7);
    CHECK(files_under(scratch.path() / "back") == files_under(scratch.path() / "first"));
}
