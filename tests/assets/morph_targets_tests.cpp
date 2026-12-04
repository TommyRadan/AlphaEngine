// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/morph_targets.hpp>
#include <assets/vertex.hpp>
#include <core/math/math.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    // A triangle with normals and two morph targets: the first lifts vertex 0
    // by 1 along +z and tips its normal towards +x, the second moves vertex 1
    // by 1 along +x. The mesh draws with weights (0.25, 0.5) and its node
    // with the mesh's, and one animation drives both weights linearly from
    // (0, 0) at 0 s to (1, 0.5) at 1 s.
    //
    // The buffer: positions (0), normals (36), uint16 indices (72), target 0
    // positions (80) and normals (116), target 1 positions (152), the key
    // times (188) and the key weights (196).
    constexpr const char* k_morph_gltf = R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "shape", "mesh": 0}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2,
                                "targets": [{"POSITION": 3, "NORMAL": 4}, {"POSITION": 5}]}],
                "weights": [0.25, 0.5],
                "extras": {"targetNames": ["lift", "stretch"]}}],
    "animations": [{"name": "breathe",
                    "channels": [{"sampler": 0, "target": {"node": 0, "path": "weights"}}],
                    "samplers": [{"input": 6, "output": 7, "interpolation": "LINEAR"}]}],
    "buffers": [{"byteLength": 212, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAABAAIAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAACAPwAAAD8="}],
    "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 36, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 72, "byteLength": 6},
                    {"buffer": 0, "byteOffset": 80, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 116, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 152, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 188, "byteLength": 8},
                    {"buffer": 0, "byteOffset": 196, "byteLength": 16}],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                   "min": [0, 0, 0], "max": [1, 1, 0]},
                  {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
                  {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"},
                  {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3",
                   "min": [0, 0, 0], "max": [0, 0, 1]},
                  {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC3"},
                  {"bufferView": 5, "componentType": 5126, "count": 3, "type": "VEC3",
                   "min": [0, 0, 0], "max": [1, 0, 0]},
                  {"bufferView": 6, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
                  {"bufferView": 7, "componentType": 5126, "count": 4, "type": "SCALAR"}]
})";

    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    std::vector<assets::vertex_position_uv_normal_tangent> records_of(const std::vector<std::byte>& bytes)
    {
        std::vector<assets::vertex_position_uv_normal_tangent> records(
            bytes.size() / sizeof(assets::vertex_position_uv_normal_tangent));
        std::memcpy(records.data(), bytes.data(), records.size() * sizeof(records.front()));
        return records;
    }

    void check_vec3(const math::vec3& actual, const math::vec3& expected)
    {
        CHECK(actual.x == doctest::Approx(expected.x));
        CHECK(actual.y == doctest::Approx(expected.y));
        CHECK(actual.z == doctest::Approx(expected.z));
    }

    using triangle = std::array<float, 9>;

    // The triangles indices [first, first + count) draw over @p vertices (the
    // records of @p mesh's layout), by their corner positions rounded to a
    // grid and each rotated to start at its smallest corner, so two meshes
    // that draw the same triangles compare equal whatever their vertex and
    // index order.
    std::multiset<triangle> triangles_of(const assets::mesh_data& mesh,
                                         const std::vector<std::byte>& vertices,
                                         std::size_t first,
                                         std::size_t count)
    {
        std::multiset<triangle> result;
        for (std::size_t i = first; i < first + count; i += 3)
        {
            std::array<std::array<float, 3>, 3> corners{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                std::memcpy(corners[c].data(),
                            vertices.data() + std::size_t{mesh.indices[i + c]} * mesh.vertex_stride,
                            sizeof(float) * 3);
                for (float& value : corners[c])
                {
                    value = std::round(value * 4096.0f) / 4096.0f;
                }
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

    // A sphere with two targets: one pushes every vertex out along its
    // normal, the other shears it by its height.
    assets::mesh_data morphing_sphere()
    {
        assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{12, 24});
        REQUIRE(mesh.format == assets::vertex_format::position_uv_normal_tangent);
        const auto records = records_of(mesh.vertex_bytes);
        assets::morph_target inflate;
        inflate.name = "inflate";
        assets::morph_target shear;
        shear.name = "shear";
        for (const auto& record : records)
        {
            inflate.positions.push_back(record.normal * 0.5f);
            inflate.normals.push_back(math::vec3{0.0f, 0.0f, 0.0f});
            shear.positions.push_back(math::vec3{record.pos.z, 0.0f, 0.0f});
        }
        mesh.morph_targets = {inflate, shear};
        return mesh;
    }
} // namespace

TEST_CASE("morph targets: a glTF primitive's targets, names, default weights and weight channel import")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("morph.gltf", k_morph_gltf);
    const assets::gltf_document document = assets::import_gltf(file);

    REQUIRE(document.primitives.size() == 1);
    const assets::mesh_data& mesh = document.primitives.front().geometry;
    CHECK(assets::morphable(mesh));
    REQUIRE(mesh.morph_targets.size() == 2);
    CHECK(mesh.morph_targets[0].name == "lift");
    CHECK(mesh.morph_targets[1].name == "stretch");
    REQUIRE(mesh.morph_targets[0].positions.size() == 3);
    REQUIRE(mesh.morph_targets[0].normals.size() == 3);
    CHECK(mesh.morph_targets[0].tangents.empty());
    CHECK(mesh.morph_targets[1].normals.empty());
    check_vec3(mesh.morph_targets[0].positions[0], math::vec3{0.0f, 0.0f, 1.0f});
    check_vec3(mesh.morph_targets[1].positions[1], math::vec3{1.0f, 0.0f, 0.0f});

    REQUIRE(document.nodes.size() == 1);
    CHECK(document.nodes[0].weights == std::vector<float>{0.25f, 0.5f});

    REQUIRE(document.animations.size() == 1);
    REQUIRE(document.animations[0].tracks.size() == 1);
    const assets::gltf_node_track& track = document.animations[0].tracks[0];
    CHECK(track.node == 0);
    CHECK(track.translation.empty());
    REQUIRE(track.weights.size() == 2);
    CHECK(track.weights[0].sample(0.5f) == doctest::Approx(0.5f));
    CHECK(track.weights[1].sample(0.5f) == doctest::Approx(0.25f));
    CHECK(track.weights[1].sample(1.0f) == doctest::Approx(0.5f));

    // Blended with the default weights: vertex 0 rises by a quarter and its
    // normal leans towards +x, vertex 1 moves half along +x.
    std::vector<std::byte> blended;
    assets::apply_morph_targets(mesh, document.nodes[0].weights, blended);
    const auto records = records_of(blended);
    REQUIRE(records.size() == 3);
    check_vec3(records[0].pos, math::vec3{0.0f, 0.0f, 0.25f});
    check_vec3(records[0].normal, math::normalize(math::vec3{0.25f, 0.0f, 1.0f}));
    check_vec3(records[1].pos, math::vec3{1.5f, 0.0f, 0.0f});
    check_vec3(records[2].pos, math::vec3{0.0f, 1.0f, 0.0f});
    check_vec3(records[2].normal, math::vec3{0.0f, 0.0f, 1.0f});
}

TEST_CASE("morph targets: zero weights and geometry without targets blend to the base records")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("morph.gltf", k_morph_gltf);
    const assets::mesh_data mesh = assets::import_gltf(file).primitives.front().geometry;

    std::vector<std::byte> blended;
    assets::apply_morph_targets(mesh, std::vector<float>{0.0f, 0.0f}, blended);
    CHECK(blended == mesh.vertex_bytes);
    assets::apply_morph_targets(mesh, {}, blended);
    CHECK(blended == mesh.vertex_bytes);

    const assets::mesh_data plain = assets::mesh_generators::generate(assets::mesh_generators::box{});
    CHECK_FALSE(assets::morphable(plain));
    CHECK_FALSE(assets::morph_position_extent(plain).has_value());
    assets::apply_morph_targets(plain, std::vector<float>{1.0f}, blended);
    CHECK(blended == plain.vertex_bytes);
}

TEST_CASE("morph targets: the position extent sums each target's reach in either direction")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::box{});
    const std::size_t vertices = mesh.vertex_bytes.size() / mesh.vertex_stride;
    assets::morph_target up;
    up.positions.assign(vertices, math::vec3{0.0f, 0.0f, 0.0f});
    up.positions[0] = math::vec3{0.0f, 0.0f, 2.0f};
    assets::morph_target sideways;
    sideways.positions.assign(vertices, math::vec3{0.0f, 0.0f, 0.0f});
    sideways.positions[1] = math::vec3{-1.0f, 0.0f, 0.0f};
    sideways.positions[2] = math::vec3{3.0f, 0.0f, -0.5f};
    mesh.morph_targets = {up, sideways};

    const std::optional<math::aabb> extent = assets::morph_position_extent(mesh);
    REQUIRE(extent.has_value());
    check_vec3(extent->min, math::vec3{-1.0f, 0.0f, -0.5f});
    check_vec3(extent->max, math::vec3{3.0f, 0.0f, 2.0f});

    // A channel that does not match the vertices makes the geometry one the
    // engine does not morph.
    mesh.morph_targets[1].normals.resize(1);
    CHECK_FALSE(assets::morphable(mesh));
}

TEST_CASE("morph targets: optimising and levels of detail keep every level's morphed triangles")
{
    const assets::mesh_data original = morphing_sphere();
    assets::mesh_data optimized = original;
    REQUIRE(assets::optimize_mesh(optimized));
    REQUIRE(assets::generate_lods(optimized) > 1);
    REQUIRE(assets::morphable(optimized));

    const std::vector<float> weights{0.75f, -0.5f};
    std::vector<std::byte> morphed_original;
    std::vector<std::byte> morphed_optimized;
    assets::apply_morph_targets(original, weights, morphed_original);
    assets::apply_morph_targets(optimized, weights, morphed_optimized);
    CHECK(triangles_of(optimized, morphed_optimized, 0, optimized.lods.front().index_count) ==
          triangles_of(original, morphed_original, 0, original.indices.size()));

    // A coarser level draws a subset of the vertices, each offset by its own
    // targets: blending it equals blending the full mesh and drawing the
    // level's indices.
    const assets::mesh_lod& coarse = optimized.lods.back();
    std::multiset<triangle> through_records;
    for (std::size_t i = coarse.first_index; i < coarse.first_index + coarse.index_count; i += 3)
    {
        assets::mesh_data single;
        single.vertex_stride = optimized.vertex_stride;
        single.format = optimized.format;
        single.indices = {0, 1, 2};
        for (std::size_t c = 0; c < 3; ++c)
        {
            const std::size_t vertex = optimized.indices[i + c];
            single.vertex_bytes.insert(
                single.vertex_bytes.end(),
                morphed_optimized.begin() + static_cast<std::ptrdiff_t>(vertex * optimized.vertex_stride),
                morphed_optimized.begin() + static_cast<std::ptrdiff_t>((vertex + 1) * optimized.vertex_stride));
        }
        const auto one = triangles_of(single, single.vertex_bytes, 0, 3);
        through_records.insert(one.begin(), one.end());
    }
    CHECK(through_records == triangles_of(optimized, morphed_optimized, coarse.first_index, coarse.index_count));
}

TEST_CASE("morph targets: a cooked model reads back with its targets, default weights and weight curves")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("morph.gltf", k_morph_gltf);
    assets::gltf_document source = assets::import_gltf(file);
    assets::optimize_mesh(source.primitives.front().geometry);

    const std::vector<std::byte> bytes = assets::write_cooked_model(source, directory.path());
    const assets::gltf_document read = assets::read_cooked_model(as_text(bytes), file, {});

    REQUIRE(read.primitives.size() == 1);
    const assets::mesh_data& before = source.primitives.front().geometry;
    const assets::mesh_data& after = read.primitives.front().geometry;
    REQUIRE(after.morph_targets.size() == before.morph_targets.size());
    for (std::size_t t = 0; t < after.morph_targets.size(); ++t)
    {
        CHECK(after.morph_targets[t].name == before.morph_targets[t].name);
        CHECK(after.morph_targets[t].positions.size() == before.morph_targets[t].positions.size());
        CHECK(after.morph_targets[t].normals.size() == before.morph_targets[t].normals.size());
        CHECK(after.morph_targets[t].tangents.size() == before.morph_targets[t].tangents.size());
    }
    CHECK(read.nodes.front().weights == source.nodes.front().weights);

    // The cooked geometry blends to the records the source blends to.
    std::vector<std::byte> source_blend;
    std::vector<std::byte> read_blend;
    assets::apply_morph_targets(before, std::vector<float>{0.6f, 0.3f}, source_blend);
    assets::apply_morph_targets(after, std::vector<float>{0.6f, 0.3f}, read_blend);
    CHECK(read_blend == source_blend);

    REQUIRE(read.animations.size() == 1);
    REQUIRE(read.animations[0].tracks.size() == 1);
    const auto& curves = read.animations[0].tracks[0].weights;
    REQUIRE(curves.size() == 2);
    for (const float time : {0.0f, 0.3f, 0.75f, 1.0f})
    {
        CHECK(curves[0].sample(time) == doctest::Approx(source.animations[0].tracks[0].weights[0].sample(time)));
        CHECK(curves[1].sample(time) == doctest::Approx(source.animations[0].tracks[0].weights[1].sample(time)));
    }
}
