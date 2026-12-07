// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <optional>
#include <string>

#include <assets/fracture.hpp>
#include <assets/mesh_generators.hpp>
#include <core/math/vec3.hpp>

namespace
{
    namespace math = core::math;
    namespace shapes = assets::mesh_generators;

    assets::fracture_settings wall_settings(unsigned int pieces = 12, std::uint32_t seed = 3)
    {
        assets::fracture_settings settings;
        settings.mesh = shapes::cache_key(shapes::box{4.0f, 0.3f, 3.0f});
        settings.pieces = pieces;
        settings.seed = seed;
        return settings;
    }

    // Twice the area-weighted sum of a piece's outward normals: zero for a
    // closed surface.
    math::vec3 open_area(const assets::fracture_piece& piece)
    {
        math::vec3 sum{};
        for (std::size_t i = 0; i + 2 < piece.indices.size(); i += 3)
        {
            const math::vec3 a = piece.vertices[piece.indices[i]].pos;
            const math::vec3 b = piece.vertices[piece.indices[i + 1]].pos;
            const math::vec3 c = piece.vertices[piece.indices[i + 2]].pos;
            sum += math::cross(b - a, c - a);
        }
        return sum;
    }
} // namespace

TEST_CASE("fracture: a .fracture.json file reads with its defaults and refuses what it cannot be")
{
    std::string error;
    const std::optional<assets::fracture_settings> settings =
        assets::parse_fracture_settings(R"({"mesh": "box:1x1x1:1x1x1:position_uv_normal_tangent"})", "test", &error);
    REQUIRE(settings.has_value());
    CHECK(settings->pieces == 16);
    CHECK(settings->seed == 1);
    CHECK(settings->uv_scale == 1.0f);

    const std::optional<assets::fracture_settings> full = assets::parse_fracture_settings(
        R"({"mesh": "box:1x1x1:1x1x1:position_uv_normal_tangent", "pieces": 40, "seed": 9, "uv_scale": 2})");
    REQUIRE(full.has_value());
    CHECK(full->pieces == 40);
    CHECK(full->seed == 9);
    CHECK(full->uv_scale == 2.0f);

    CHECK_FALSE(assets::parse_fracture_settings(R"({"pieces": 4})", "test", &error).has_value());
    CHECK(error.find("mesh") != std::string::npos);
    CHECK_FALSE(assets::parse_fracture_settings(R"({"mesh": "box:1x1x1", "pieces": 1})", "test", &error));
    CHECK_FALSE(assets::parse_fracture_settings(R"({"mesh": "box:1x1x1", "pieces": 100000})", "test", &error));
    CHECK_FALSE(assets::parse_fracture_settings(R"({"mesh": "box:1x1x1", "uv_scale": 0})", "test", &error));
    CHECK_FALSE(assets::parse_fracture_settings("[1, 2]", "test", &error));
    CHECK_FALSE(assets::parse_fracture_settings("{", "test", &error));

    std::optional<assets::fracture_settings> unknown =
        assets::parse_fracture_settings(R"({"mesh": "not a shape"})", "test", &error);
    REQUIRE(unknown.has_value());
    CHECK_FALSE(assets::build_fracture(*unknown, &error).has_value());
}

TEST_CASE("fracture: a box breaks into closed convex pieces that fill it")
{
    const std::optional<assets::fractured_mesh> fracture = assets::build_fracture(wall_settings());
    REQUIRE(fracture.has_value());
    CHECK(fracture->pieces.size() >= 8);
    CHECK(fracture->pieces.size() <= 12);
    CHECK(fracture->volume == doctest::Approx(4.0f * 0.3f * 3.0f).epsilon(1.0e-3));

    float volume = 0.0f;
    bool inside_faces = false;
    for (const assets::fracture_piece& piece : fracture->pieces)
    {
        volume += piece.volume;
        CHECK(piece.volume > 0.0f);
        CHECK(piece.hull.size() >= 4);
        CHECK(piece.indices.size() % 3 == 0);
        CHECK(piece.inside.size() * 3 == piece.indices.size());
        CHECK(math::length(open_area(piece)) < 1.0e-3f);
        // Every corner lies inside the box, and the centre of mass inside the piece's corners.
        for (const math::vec3& corner : piece.hull)
        {
            const math::vec3 at = corner + piece.center;
            CHECK(std::abs(at.x) <= 2.0f + 1.0e-4f);
            CHECK(std::abs(at.y) <= 0.15f + 1.0e-4f);
            CHECK(std::abs(at.z) <= 1.5f + 1.0e-4f);
        }
        for (const std::uint8_t flag : piece.inside)
        {
            inside_faces = inside_faces || flag != 0;
        }
    }
    CHECK(volume == doctest::Approx(fracture->volume).epsilon(1.0e-5));
    CHECK(inside_faces);

    const assets::mesh_data drawn = assets::fracture_piece_mesh(fracture->pieces.front());
    CHECK(drawn.format == assets::vertex_format::position_uv_normal_tangent);
    CHECK(drawn.indices.size() == fracture->pieces.front().indices.size());
}

TEST_CASE("fracture: the same settings cut the same pieces, and the cooked form reads back as it was")
{
    const std::optional<assets::fractured_mesh> first = assets::build_fracture(wall_settings());
    const std::optional<assets::fractured_mesh> again = assets::build_fracture(wall_settings());
    const std::optional<assets::fractured_mesh> other = assets::build_fracture(wall_settings(12, 4));
    REQUIRE(first.has_value());
    REQUIRE(again.has_value());
    REQUIRE(other.has_value());
    const std::vector<std::byte> bytes = assets::write_cooked_fracture(*first);
    CHECK(bytes == assets::write_cooked_fracture(*again));
    CHECK(bytes != assets::write_cooked_fracture(*other));

    std::string error;
    const std::optional<assets::fractured_mesh> read = assets::read_cooked_fracture(bytes, &error);
    REQUIRE(read.has_value());
    CHECK(assets::write_cooked_fracture(*read) == bytes);

    std::vector<std::byte> cut{bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() / 2)};
    CHECK_FALSE(assets::read_cooked_fracture(cut, &error).has_value());
    std::vector<std::byte> wrong = bytes;
    wrong[0] = std::byte{'X'};
    CHECK_FALSE(assets::read_cooked_fracture(wrong, &error).has_value());
}

TEST_CASE("fracture: a round shape breaks inside its own surface")
{
    assets::fracture_settings settings;
    settings.mesh = shapes::cache_key(shapes::cylinder{0.5f, 0.5f, 1.0f});
    settings.pieces = 6;
    const std::optional<assets::fractured_mesh> fracture = assets::build_fracture(settings);
    REQUIRE(fracture.has_value());
    CHECK(fracture->pieces.size() >= 3);
    // A cylinder of radius 0.5 and height 1, its faceted surface a little under pi / 4.
    CHECK(fracture->volume < 0.7854f);
    CHECK(fracture->volume > 0.70f);
}
