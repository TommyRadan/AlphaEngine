// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/cook.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/strands.hpp>
#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    std::string base64(const std::vector<std::byte>& bytes)
    {
        static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for (std::size_t i = 0; i < bytes.size(); i += 3)
        {
            uint32_t chunk = static_cast<uint32_t>(bytes[i]) << 16;
            if (i + 1 < bytes.size())
            {
                chunk |= static_cast<uint32_t>(bytes[i + 1]) << 8;
            }
            if (i + 2 < bytes.size())
            {
                chunk |= static_cast<uint32_t>(bytes[i + 2]);
            }
            out += digits[(chunk >> 18) & 63];
            out += digits[(chunk >> 12) & 63];
            out += i + 1 < bytes.size() ? digits[(chunk >> 6) & 63] : '=';
            out += i + 2 < bytes.size() ? digits[chunk & 63] : '=';
        }
        return out;
    }

    template<typename T>
    void append(std::vector<std::byte>& bytes, const std::vector<T>& values)
    {
        const std::size_t at = bytes.size();
        bytes.resize(at + values.size() * sizeof(T));
        std::memcpy(bytes.data() + at, values.data(), values.size() * sizeof(T));
        while (bytes.size() % 4 != 0)
        {
            bytes.push_back(std::byte{0});
        }
    }

    // A mesh of one triangle in the z = 0 plane and, beside it, two line
    // primitives: a LINES primitive whose four segments, listed out of
    // order, chain into two strands, and a LINE_STRIP of three points with
    // radii.
    std::string hair_gltf()
    {
        const std::vector<float> triangle{0, 0, 0, 1, 0, 0, 0, 1, 0};
        const std::vector<uint16_t> triangle_indices{0, 1, 2};
        // Strand A rises from (0.1, 0.1, 0) through 3 points; strand B
        // from (0.6, 0.2, 0.01) through 3 points.
        const std::vector<float> lines{0.1f,
                                       0.1f,
                                       0.0f,
                                       0.1f,
                                       0.1f,
                                       0.5f,
                                       0.1f,
                                       0.2f,
                                       1.0f,
                                       0.6f,
                                       0.2f,
                                       0.01f,
                                       0.6f,
                                       0.2f,
                                       0.5f,
                                       0.7f,
                                       0.2f,
                                       1.0f};
        const std::vector<uint16_t> segments{4, 5, 0, 1, 3, 4, 1, 2};
        const std::vector<float> strip{0.2f, 0.6f, 0.0f, 0.2f, 0.6f, 0.4f, 0.2f, 0.7f, 0.8f};
        const std::vector<float> strip_radii{0.003f, 0.002f, 0.001f};

        std::vector<std::byte> buffer;
        append(buffer, triangle);         // 0, 36
        append(buffer, triangle_indices); // 36, 6 (+2)
        append(buffer, lines);            // 44, 72
        append(buffer, segments);         // 116, 16
        append(buffer, strip);            // 132, 36
        append(buffer, strip_radii);      // 168, 12
        return R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "head", "mesh": 0}],
    "meshes": [{"primitives": [
        {"attributes": {"POSITION": 0}, "indices": 1},
        {"attributes": {"POSITION": 2}, "indices": 3, "mode": 1},
        {"attributes": {"POSITION": 4, "_RADIUS": 5}, "mode": 3}]}],
    "buffers": [{"byteLength": )" +
               std::to_string(buffer.size()) + R"(, "uri": "data:application/octet-stream;base64,)" + base64(buffer) +
               R"("}],
    "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 36, "byteLength": 6},
                    {"buffer": 0, "byteOffset": 44, "byteLength": 72},
                    {"buffer": 0, "byteOffset": 116, "byteLength": 16},
                    {"buffer": 0, "byteOffset": 132, "byteLength": 36},
                    {"buffer": 0, "byteOffset": 168, "byteLength": 12}],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                  {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
                  {"bufferView": 2, "componentType": 5126, "count": 6, "type": "VEC3", "min": [0.1, 0.1, 0], "max": [0.7, 0.2, 1]},
                  {"bufferView": 3, "componentType": 5123, "count": 8, "type": "SCALAR"},
                  {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0.2, 0.6, 0], "max": [0.2, 0.7, 0.8]},
                  {"bufferView": 5, "componentType": 5126, "count": 3, "type": "SCALAR"}]
})";
    }

    // A unit square in the z = 0 plane, as two triangles facing +z.
    const std::vector<math::vec3> k_square{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    const std::vector<uint32_t> k_square_indices{0, 1, 2, 0, 2, 3};

    bool near(const math::vec3& a, const math::vec3& b, float tolerance = 1e-5f)
    {
        return math::distance(a, b) <= tolerance;
    }

    // A wavy 16 x 16 grid of quads in the xy plane, its triangles listed in
    // a scrambled order so the cook's optimiser reorders them, and 24
    // LINE_STRIP strands rising from points over it.
    std::string scalp_gltf()
    {
        constexpr int cells = 16;
        std::vector<float> grid;
        for (int y = 0; y <= cells; ++y)
        {
            for (int x = 0; x <= cells; ++x)
            {
                const float fx = static_cast<float>(x) / cells;
                const float fy = static_cast<float>(y) / cells;
                grid.insert(grid.end(), {fx, fy, 0.05f * std::sin(fx * 9.0f) * std::cos(fy * 7.0f)});
            }
        }
        std::vector<uint16_t> triangles;
        constexpr int quads = cells * cells;
        for (int q = 0; q < quads; ++q)
        {
            const int cell = (q * 37) % quads;
            const auto corner = [](int x, int y) { return static_cast<uint16_t>(y * (cells + 1) + x); };
            const int x = cell % cells;
            const int y = cell / cells;
            triangles.insert(triangles.end(), {corner(x, y), corner(x + 1, y), corner(x + 1, y + 1)});
            triangles.insert(triangles.end(), {corner(x, y), corner(x + 1, y + 1), corner(x, y + 1)});
        }
        std::vector<float> strands;
        for (int s = 0; s < 24; ++s)
        {
            const float x = 0.05f + 0.9f * static_cast<float>((s * 7) % 24) / 24.0f;
            const float y = 0.05f + 0.9f * static_cast<float>(s) / 24.0f;
            strands.insert(strands.end(), {x, y, 0.2f, x, y, 0.4f});
        }
        std::vector<uint16_t> segments;
        for (uint16_t s = 0; s < 24; ++s)
        {
            segments.insert(segments.end(), {static_cast<uint16_t>(s * 2), static_cast<uint16_t>(s * 2 + 1)});
        }

        std::vector<std::byte> buffer;
        append(buffer, grid);
        const std::size_t triangles_at = buffer.size();
        append(buffer, triangles);
        const std::size_t strands_at = buffer.size();
        append(buffer, strands);
        const std::size_t segments_at = buffer.size();
        append(buffer, segments);
        const auto view = [](std::size_t offset, std::size_t length)
        {
            return R"({"buffer": 0, "byteOffset": )" + std::to_string(offset) + R"(, "byteLength": )" +
                   std::to_string(length) + "}";
        };
        return R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "scalp", "mesh": 0}],
    "meshes": [{"primitives": [
        {"attributes": {"POSITION": 0}, "indices": 1},
        {"attributes": {"POSITION": 2}, "indices": 3, "mode": 1}]}],
    "buffers": [{"byteLength": )" +
               std::to_string(buffer.size()) + R"(, "uri": "data:application/octet-stream;base64,)" + base64(buffer) +
               R"("}],
    "bufferViews": [)" +
               view(0, grid.size() * 4) + ", " + view(triangles_at, triangles.size() * 2) + ", " +
               view(strands_at, strands.size() * 4) + ", " + view(segments_at, segments.size() * 2) + R"(],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": )" +
               std::to_string(grid.size() / 3) + R"(, "type": "VEC3", "min": [0, 0, -0.05], "max": [1, 1, 0.05]},
                  {"bufferView": 1, "componentType": 5123, "count": )" +
               std::to_string(triangles.size()) + R"(, "type": "SCALAR"},
                  {"bufferView": 2, "componentType": 5126, "count": 48, "type": "VEC3", "min": [0, 0, 0.2], "max": [1, 1, 0.4]},
                  {"bufferView": 3, "componentType": 5123, "count": 48, "type": "SCALAR"}]
})";
    }

    // Where @p root lies on @p mesh, whose records lead with their position.
    math::vec3 root_on(const assets::strand_root& root, const assets::mesh_data& mesh)
    {
        std::vector<math::vec3> positions(mesh.vertex_bytes.size() / mesh.vertex_stride);
        for (std::size_t v = 0; v < positions.size(); ++v)
        {
            std::memcpy(&positions[v], mesh.vertex_bytes.data() + v * mesh.vertex_stride, sizeof(math::vec3));
        }
        return assets::strand_root_position(root, positions, mesh.indices);
    }
} // namespace

TEST_CASE("strands: glTF lines chain into strands rooted where no segment ends, bound to the mesh's triangles")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("hair.gltf", hair_gltf());
    const assets::gltf_document document = assets::import_gltf(file);

    REQUIRE(document.primitives.size() == 1);
    REQUIRE(document.strands.size() == 1);
    REQUIRE(document.nodes.size() == 1);
    CHECK(document.nodes[0].strands == 0);

    const assets::gltf_strands& hair = document.strands[0];
    CHECK(hair.key == document.identity + "#mesh0/strands");
    CHECK(hair.scalp == 0);
    std::string error;
    CHECK(assets::validate_strands(hair.strands, error));
    REQUIRE(hair.strands.count() == 3);

    // The LINES strands in the order of their roots' segments in the file:
    // A (its root segment 0-1 is listed before B's 3-4), then B.
    const auto a = hair.strands.strand(0);
    REQUIRE(a.size() == 3);
    CHECK(near(a[0], {0.1f, 0.1f, 0.0f}));
    CHECK(near(a[1], {0.1f, 0.1f, 0.5f}));
    CHECK(near(a[2], {0.1f, 0.2f, 1.0f}));
    const auto b = hair.strands.strand(1);
    REQUIRE(b.size() == 3);
    CHECK(near(b[0], {0.6f, 0.2f, 0.01f}));
    CHECK(near(b[2], {0.7f, 0.2f, 1.0f}));

    // The strip, with its radii; the LINES strands, which carry none, are
    // given the radius 0.
    const auto strip = hair.strands.strand(2);
    REQUIRE(strip.size() == 3);
    CHECK(near(strip[0], {0.2f, 0.6f, 0.0f}));
    REQUIRE(hair.strands.radii.size() == hair.strands.points.size());
    CHECK(hair.strands.radii[6] == doctest::Approx(0.003f));
    CHECK(hair.strands.radii[8] == doctest::Approx(0.001f));
    CHECK(hair.strands.radii[0] == 0.0f);

    // Every root lies on the triangle; B's, 1 cm above it, binds to the
    // point under it.
    REQUIRE(hair.strands.roots.size() == 3);
    const std::vector<math::vec3> positions{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const std::vector<uint32_t> indices{0, 1, 2};
    for (const assets::strand_root& root : hair.strands.roots)
    {
        CHECK(root.triangle == 0);
        CHECK(root.barycentric.x + root.barycentric.y + root.barycentric.z == doctest::Approx(1.0f));
    }
    CHECK(near(assets::strand_root_position(hair.strands.roots[0], positions, indices), {0.1f, 0.1f, 0.0f}));
    CHECK(near(assets::strand_root_position(hair.strands.roots[1], positions, indices), {0.6f, 0.2f, 0.0f}));
}

TEST_CASE("strands: a cooked model keeps its strands and the nodes drawing them")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("hair.gltf", hair_gltf());
    const assets::gltf_document source = assets::import_gltf(file);

    const std::vector<std::byte> bytes = assets::write_cooked_model(source, directory.path());
    const assets::gltf_document cooked =
        assets::read_cooked_model(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()},
                                  "hair.gltf",
                                  [](const std::string&) { return std::optional<assets::image>{}; });

    REQUIRE(cooked.strands.size() == 1);
    CHECK(cooked.nodes[0].strands == 0);
    const assets::gltf_strands& hair = cooked.strands[0];
    CHECK(hair.key == cooked.identity + "#mesh0/strands");
    CHECK(hair.scalp == 0);
    CHECK(hair.strands.points.size() == source.strands[0].strands.points.size());
    CHECK(hair.strands.offsets == source.strands[0].strands.offsets);
    CHECK(hair.strands.radii == source.strands[0].strands.radii);
    REQUIRE(hair.strands.roots.size() == 3);
    CHECK(hair.strands.roots[1].triangle == source.strands[0].strands.roots[1].triangle);
    CHECK(near(hair.strands.roots[1].barycentric, source.strands[0].strands.roots[1].barycentric, 0.0f));

    // Version 14 ends before the strands, and reads as a model without any.
    assets::gltf_document plain = source;
    plain.strands.clear();
    plain.nodes[0].strands = assets::gltf_npos;
    std::vector<std::byte> version_14 = assets::write_cooked_model(plain, directory.path());
    version_14.resize(version_14.size() - sizeof(uint32_t) - sizeof(uint64_t));
    const uint32_t fourteen = 14;
    std::memcpy(version_14.data() + 8, &fourteen, sizeof(fourteen));
    const assets::gltf_document earlier =
        assets::read_cooked_model(std::string_view{reinterpret_cast<const char*>(version_14.data()), version_14.size()},
                                  "hair.gltf",
                                  [](const std::string&) { return std::optional<assets::image>{}; });
    CHECK(earlier.strands.empty());
    CHECK(earlier.nodes[0].strands == assets::gltf_npos);
}

TEST_CASE("strands: a root binds to the nearest triangle's nearest point, off the mesh's edge too")
{
    assets::strand_set strands;
    const std::vector<math::vec3> over_second{{0.25f, 0.75f, 0.3f}, {0.25f, 0.75f, 1.0f}};
    const std::vector<math::vec3> past_corner{{1.5f, 1.5f, 0.0f}, {1.5f, 1.5f, 1.0f}};
    strands.add(over_second);
    strands.add(past_corner);
    assets::bind_strand_roots(strands, k_square, k_square_indices);

    REQUIRE(strands.roots.size() == 2);
    CHECK(strands.roots[0].triangle == 1);
    CHECK(near(assets::strand_root_position(strands.roots[0], k_square, k_square_indices), {0.25f, 0.75f, 0.0f}));
    CHECK(near(assets::strand_root_position(strands.roots[1], k_square, k_square_indices), {1.0f, 1.0f, 0.0f}));

    // A mesh of degenerate triangles binds nothing.
    assets::strand_set unbound;
    unbound.add(over_second);
    const std::vector<math::vec3> flat{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    assets::bind_strand_roots(unbound, flat, std::vector<uint32_t>{0, 1, 2});
    CHECK(unbound.roots.empty());
    CHECK(near(assets::strand_root_position(assets::strand_root{}, flat, std::vector<uint32_t>{0, 1, 2}), {0, 0, 0}));
}

TEST_CASE("strands: a set that breaks a rule is refused with the reason")
{
    std::string error;
    assets::strand_set strands;
    const std::vector<math::vec3> one{{0, 0, 0}};
    strands.add(one);
    CHECK_FALSE(assets::validate_strands(strands, error));
    CHECK(error.find("fewer than two") != std::string::npos);

    assets::strand_set radii;
    const std::vector<math::vec3> two{{0, 0, 0}, {0, 0, 1}};
    const std::vector<float> negative{0.001f, -1.0f};
    radii.add(two, negative);
    CHECK_FALSE(assets::validate_strands(radii, error));

    assets::strand_set roots;
    roots.add(two);
    roots.roots.resize(2);
    CHECK_FALSE(assets::validate_strands(roots, error));

    CHECK(assets::validate_strands(assets::strand_set{}, error));
}

TEST_CASE("strands: guides spread over the roots and every strand follows its three nearest, weights summing to 1")
{
    assets::strand_set strands;
    for (int y = 0; y < 10; ++y)
    {
        for (int x = 0; x < 10; ++x)
        {
            const math::vec3 root{static_cast<float>(x), static_cast<float>(y), 0.0f};
            const std::vector<math::vec3> points{root, root + math::vec3{0, 0, 1}};
            strands.add(points);
        }
    }
    const assets::strand_asset asset = assets::make_strand_asset(strands, 4);

    REQUIRE(asset.guide_strands.size() == 4);
    REQUIRE(asset.guides.count() == 4);
    // Farthest-point sampling from strand 0 takes the grid's corners.
    CHECK(asset.guide_strands[0] == 0);
    CHECK(asset.guide_strands[1] == 99);
    CHECK(((asset.guide_strands[2] == 9 && asset.guide_strands[3] == 90) ||
           (asset.guide_strands[2] == 90 && asset.guide_strands[3] == 9)));
    CHECK(near(asset.guides.strand(1)[0], {9, 9, 0}));

    REQUIRE(asset.interpolation.size() == 100);
    for (std::size_t s = 0; s < 100; ++s)
    {
        const assets::strand_guide_weights& weights = asset.interpolation[s];
        CHECK(weights.weights[0] + weights.weights[1] + weights.weights[2] == doctest::Approx(1.0f));
        for (std::size_t slot = 0; slot < 3; ++slot)
        {
            CHECK(weights.guides[slot] < 4);
            CHECK(weights.weights[slot] >= 0.0f);
        }
    }
    // A guide follows itself alone; a strand beside a corner leans on it.
    CHECK(asset.interpolation[99].guides[0] == 1);
    CHECK(asset.interpolation[99].weights[0] == 1.0f);
    CHECK(asset.interpolation[1].guides[0] == 0);
    CHECK(asset.interpolation[1].weights[0] > asset.interpolation[1].weights[1]);

    // More guides than strands is every strand.
    CHECK(assets::make_strand_asset(strands, 1000).guide_strands.size() == 100);
    CHECK(assets::make_strand_asset(assets::strand_set{}, 8).guide_strands.empty());
}

TEST_CASE("strands: a groom grows its density over the scalp, bound, combed, and the same every time")
{
    assets::groom_description groom;
    groom.density = 400.0f;
    groom.length = 0.5f;
    groom.length_variation = 0.0f;
    groom.segments = 4;
    groom.root_radius = 0.002f;
    groom.tip_radius = 0.0005f;
    groom.guides = 8;
    groom.seed = 3;

    const assets::strand_asset grown = assets::grow_groom(groom, k_square, k_square_indices);
    std::string error;
    CHECK(assets::validate_strands(grown.render, error));
    REQUIRE(grown.render.count() == 400);
    CHECK(grown.guides.count() == 8);
    REQUIRE(grown.render.roots.size() == 400);
    for (std::size_t s = 0; s < grown.render.count(); ++s)
    {
        const auto points = grown.render.strand(s);
        REQUIRE(points.size() == 5);
        // Rooted on the square, where its binding says, rising along +z by
        // the full length.
        CHECK(near(points[0], assets::strand_root_position(grown.render.roots[s], k_square, k_square_indices)));
        CHECK(points[0].z == doctest::Approx(0.0f));
        CHECK(points[4].z == doctest::Approx(0.5f));
        CHECK(points[0].x >= 0.0f);
        CHECK(points[0].x <= 1.0f);
    }
    CHECK(grown.render.radii[0] == doctest::Approx(0.002f));
    CHECK(grown.render.radii[4] == doctest::Approx(0.0005f));

    // Every root is drawn by area: each half of the square holds about
    // half of the strands.
    int on_first = 0;
    for (const assets::strand_root& root : grown.render.roots)
    {
        on_first += root.triangle == 0 ? 1 : 0;
    }
    CHECK(on_first > 160);
    CHECK(on_first < 240);

    // The same groom grows the same bytes; another seed does not.
    const assets::strand_asset again = assets::grow_groom(groom, k_square, k_square_indices);
    CHECK(std::memcmp(again.render.points.data(),
                      grown.render.points.data(),
                      grown.render.points.size() * sizeof(math::vec3)) == 0);
    assets::groom_description reseeded = groom;
    reseeded.seed = 4;
    CHECK_FALSE(
        near(assets::grow_groom(reseeded, k_square, k_square_indices).render.points[0], grown.render.points[0]));

    // A combed groom bends toward the comb: its tips lean along -x.
    assets::groom_description combed = groom;
    combed.comb = {-1.0f, 0.0f, 0.0f};
    combed.comb_strength = 1.0f;
    const assets::strand_asset leaning = assets::grow_groom(combed, k_square, k_square_indices);
    for (std::size_t s = 0; s < leaning.render.count(); s += 37)
    {
        const auto points = leaning.render.strand(s);
        CHECK(points[4].x < points[0].x - 0.1f);
        CHECK(points[4].z < 0.5f);
    }

    // The limit caps the count; a scalp without area grows nothing.
    assets::groom_description capped = groom;
    capped.max_strands = 10;
    CHECK(assets::grow_groom(capped, k_square, k_square_indices).render.count() == 10);
    const std::vector<math::vec3> flat{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    CHECK(assets::grow_groom(groom, flat, std::vector<uint32_t>{0, 1, 2}).render.count() == 0);
}

TEST_CASE("strands: clumping pulls tips toward their clump's centre and curl winds about the axis, the roots kept")
{
    assets::groom_description groom;
    groom.density = 200.0f;
    groom.length = 1.0f;
    groom.length_variation = 0.0f;
    groom.segments = 8;
    groom.guides = 4;
    const assets::strand_asset plain = assets::grow_groom(groom, k_square, k_square_indices);

    // Clumped: the tips gather, so their mean distance to their nearest
    // other tip shrinks, while every root stays where it grew.
    assets::groom_description clumped = groom;
    clumped.clumps = 8;
    clumped.clump_strength = 0.9f;
    const assets::strand_asset gathered = assets::grow_groom(clumped, k_square, k_square_indices);
    REQUIRE(gathered.render.count() == plain.render.count());
    const auto nearest_tips = [](const assets::strand_set& strands)
    {
        float sum = 0.0f;
        for (std::size_t s = 0; s < strands.count(); ++s)
        {
            float nearest = 1e9f;
            for (std::size_t o = 0; o < strands.count(); ++o)
            {
                if (o != s)
                {
                    nearest = std::min(nearest, math::distance(strands.strand(s).back(), strands.strand(o).back()));
                }
            }
            sum += nearest;
        }
        return sum / static_cast<float>(strands.count());
    };
    for (std::size_t s = 0; s < plain.render.count(); ++s)
    {
        CHECK(near(gathered.render.strand(s).front(), plain.render.strand(s).front()));
    }
    CHECK(nearest_tips(gathered.render) < nearest_tips(plain.render) * 0.5f);

    // Curled: each point lies the curl's radius, grown along the strand,
    // off the straight axis, and the root on it.
    assets::groom_description curled = groom;
    curled.curl_radius = 0.05f;
    curled.curl_turns = 2.0f;
    const assets::strand_asset wound = assets::grow_groom(curled, k_square, k_square_indices);
    for (std::size_t s = 0; s < wound.render.count(); s += 17)
    {
        const auto points = wound.render.strand(s);
        const math::vec3 root = points.front();
        CHECK(near(root, plain.render.strand(s).front()));
        for (std::size_t k = 1; k < points.size(); ++k)
        {
            const float t = static_cast<float>(k) / 8.0f;
            const math::vec3 off = points[k] - math::vec3{root.x, root.y, points[k].z};
            CHECK(math::length(off) == doctest::Approx(0.05f * t).epsilon(1e-3));
        }
    }
}

TEST_CASE("strands: a groom file is read, and one that breaks a limit is refused with the reason")
{
    std::string error;
    const std::optional<assets::groom_description> groom = assets::parse_groom(R"({
        "version": 1,
        "scalp": {"model": "characters/head.gltf", "node": "head"},
        "length": 0.12, "length_variation": 0.25, "density": 30000, "max_strands": 20000, "segments": 12,
        "root_radius": 0.0004, "tip_radius": 0.0001, "comb": [0, 0, -1], "comb_strength": 0.6,
        "clumps": 200, "clump_strength": 0.5, "curl_radius": 0.004, "curl_turns": 3, "guides": 256, "seed": 7
    })",
                                                                               error);
    REQUIRE(groom.has_value());
    CHECK(groom->scalp_model == "characters/head.gltf");
    CHECK(groom->scalp_node == "head");
    CHECK(groom->length == doctest::Approx(0.12f));
    CHECK(groom->segments == 12);
    CHECK(groom->comb.z == -1.0f);
    CHECK(groom->clumps == 200);
    CHECK(groom->guides == 256);
    CHECK(groom->seed == 7);

    // The defaults stand for what a file leaves out.
    const auto minimal = assets::parse_groom(R"({"version": 1})", error);
    REQUIRE(minimal.has_value());
    CHECK(minimal->segments == assets::groom_description{}.segments);

    CHECK_FALSE(assets::parse_groom("[]", error).has_value());
    CHECK_FALSE(assets::parse_groom(R"({"version": 2})", error).has_value());
    CHECK_FALSE(assets::parse_groom(R"({"version": 1, "length": -1})", error).has_value());
    CHECK(error.find("length") != std::string::npos);
    CHECK_FALSE(assets::parse_groom(R"({"version": 1, "segments": 0})", error).has_value());
    CHECK_FALSE(assets::parse_groom(R"({"version": 1, "segments": 65})", error).has_value());
    CHECK_FALSE(assets::parse_groom(R"({"version": 1, "clump_strength": 2})", error).has_value());
    CHECK_FALSE(assets::parse_groom(R"({"version": 1, "comb": [0, 1]})", error).has_value());
    CHECK_FALSE(assets::parse_groom(R"({"version": 1, "scalp": {"model": 3}})", error).has_value());
}

TEST_CASE("strands: the cook binds the roots again to the scalp it reorders, so they lie where the loose import's do")
{
    tests::temporary_directory source;
    source.write_file("models/scalp.gltf", scalp_gltf());
    const assets::gltf_document loose = assets::import_gltf(source.path() / "models/scalp.gltf");
    REQUIRE(loose.strands.size() == 1);
    REQUIRE(loose.strands[0].strands.roots.size() == 24);

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path(), output.path());
    }
    REQUIRE(report.ok());
    REQUIRE(report.models == 1);
    std::filesystem::path amodel;
    for (const auto& entry : std::filesystem::directory_iterator(output.path() / "cooked"))
    {
        if (entry.path().extension() == ".amodel")
        {
            amodel = entry.path();
        }
    }
    REQUIRE_FALSE(amodel.empty());
    const std::string bytes = tests::read_file(amodel);
    const assets::gltf_document cooked = assets::read_cooked_model(
        bytes, "models/scalp.gltf", [](const std::string&) { return std::optional<assets::image>{}; });
    REQUIRE(cooked.strands.size() == 1);
    REQUIRE(cooked.strands[0].scalp == 0);

    // The optimiser reordered the triangles, so a root keeping the loose
    // import's triangle would land elsewhere; bound again, each lies where
    // the loose one does.
    const assets::mesh_data& loose_scalp = loose.primitives[0].geometry;
    const assets::mesh_data& cooked_scalp = cooked.primitives[0].geometry;
    REQUIRE(cooked_scalp.indices != loose_scalp.indices);
    int moved = 0;
    for (std::size_t s = 0; s < 24; ++s)
    {
        CAPTURE(s);
        const assets::strand_root& cooked_root = cooked.strands[0].strands.roots[s];
        const math::vec3 loose_point = root_on(loose.strands[0].strands.roots[s], loose_scalp);
        CHECK(near(root_on(cooked_root, cooked_scalp), loose_point, 1e-4f));
        moved += cooked_root.triangle != loose.strands[0].strands.roots[s].triangle ? 1 : 0;
    }
    CHECK(moved > 0);
}

TEST_CASE("strands: offsets that wrap around are refused, and a cooked model holding them is not read")
{
    std::string error;
    assets::strand_set wrapped;
    wrapped.points.assign(4, math::vec3{0, 0, 0});
    wrapped.offsets = {0, 0xFFFFFFFEu, 4};
    CHECK_FALSE(assets::validate_strands(wrapped, error));

    assets::gltf_document source;
    source.identity = "models/wrapped.glb";
    source.strands.push_back(assets::gltf_strands{"models/wrapped.glb#mesh0/strands", wrapped, assets::gltf_npos});
    const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_THROWS(assets::read_cooked_model(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()},
                                           "models/wrapped.glb",
                                           [](const std::string&) { return std::optional<assets::image>{}; }));
}

TEST_CASE("strands: a groom grows the same roots over a scalp whatever order its triangles and corners are listed in")
{
    assets::groom_description groom;
    groom.density = 300.0f;
    groom.guides = 4;
    const std::vector<math::vec3> positions{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {2, 0, 0}, {2, 1, 0}};
    const std::vector<uint32_t> listed{0, 1, 2, 0, 2, 3, 1, 4, 5, 1, 5, 2};
    // The triangles reversed, each turned to start at another corner.
    const std::vector<uint32_t> reordered{5, 2, 1, 4, 5, 1, 3, 0, 2, 2, 0, 1};
    const assets::strand_asset a = assets::grow_groom(groom, positions, listed);
    const assets::strand_asset b = assets::grow_groom(groom, positions, reordered);
    REQUIRE(a.render.count() == b.render.count());
    REQUIRE(a.render.count() > 0);
    for (std::size_t s = 0; s < a.render.count(); ++s)
    {
        CAPTURE(s);
        CHECK(near(a.render.strand(s)[0], b.render.strand(s)[0], 1e-5f));
        CHECK(near(assets::strand_root_position(a.render.roots[s], positions, listed),
                   assets::strand_root_position(b.render.roots[s], positions, reordered),
                   1e-5f));
    }
    CHECK(a.guide_strands == b.guide_strands);
}
