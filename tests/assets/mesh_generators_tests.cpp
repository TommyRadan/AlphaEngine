// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/vertex.hpp>
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>
#include <core/math/vec3.hpp>

namespace
{
    namespace shapes = assets::mesh_generators;
    using record = assets::vertex_position_uv_normal_tangent;

    std::vector<record> records_of(const assets::mesh_data& mesh)
    {
        std::vector<record> records(mesh.vertex_bytes.size() / sizeof(record));
        std::memcpy(records.data(), mesh.vertex_bytes.data(), records.size() * sizeof(record));
        return records;
    }

    bool finite(const core::math::vec3& v)
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    // What every generated mesh must be: whole records of the tangent format, indexed triangles that only name
    // vertices that exist, finite attributes, unit normals, bounds around every vertex and triangles wound
    // counter-clockwise seen from the side their normals face.
    void check_well_formed(const assets::mesh_data& mesh)
    {
        REQUIRE(mesh.format == assets::vertex_format::position_uv_normal_tangent);
        REQUIRE(mesh.vertex_stride == sizeof(record));
        REQUIRE(mesh.vertex_stride == assets::vertex_format_stride(mesh.format));
        REQUIRE(mesh.vertex_bytes.size() % mesh.vertex_stride == 0);
        const std::vector<record> vertices = records_of(mesh);
        REQUIRE_FALSE(vertices.empty());

        REQUIRE_FALSE(mesh.indices.empty());
        CHECK(mesh.indices.size() % 3 == 0);
        CHECK(*std::max_element(mesh.indices.begin(), mesh.indices.end()) < vertices.size());

        std::size_t bad_attributes = 0;
        std::size_t bad_normals = 0;
        for (const record& vertex : vertices)
        {
            if (!finite(vertex.pos) || !finite(vertex.normal) || !std::isfinite(vertex.uv.x) ||
                !std::isfinite(vertex.uv.y) || !std::isfinite(vertex.tangent.x) || !std::isfinite(vertex.tangent.w))
            {
                ++bad_attributes;
            }
            if (std::abs(core::math::length(vertex.normal) - 1.0f) > 1.0e-3f)
            {
                ++bad_normals;
            }
        }
        CHECK(bad_attributes == 0);
        CHECK(bad_normals == 0);

        const std::optional<core::math::aabb> bounds = mesh.compute_bounds();
        REQUIRE(bounds.has_value());
        std::size_t outside = 0;
        for (const record& vertex : vertices)
        {
            if (!bounds->contains(vertex.pos))
            {
                ++outside;
            }
        }
        CHECK(outside == 0);

        std::size_t inward = 0;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        {
            const record& a = vertices[mesh.indices[i]];
            const record& b = vertices[mesh.indices[i + 1]];
            const record& c = vertices[mesh.indices[i + 2]];
            const core::math::vec3 face = core::math::cross(b.pos - a.pos, c.pos - a.pos);
            // Degenerate triangles (a sphere's poles) have no side to face.
            if (core::math::length(face) < 1.0e-6f)
            {
                continue;
            }
            if (core::math::dot(face, a.normal + b.normal + c.normal) <= 0.0f)
            {
                ++inward;
            }
        }
        CHECK(inward == 0);
    }

    core::math::aabb bounds_of(const assets::mesh_data& mesh)
    {
        const std::optional<core::math::aabb> bounds = mesh.compute_bounds();
        REQUIRE(bounds.has_value());
        return *bounds;
    }

    // Every vertex lies at @p radius from the origin.
    void check_on_sphere(const assets::mesh_data& mesh, float radius)
    {
        std::size_t off = 0;
        for (const record& vertex : records_of(mesh))
        {
            if (std::abs(core::math::length(vertex.pos) - radius) > 1.0e-4f * radius)
            {
                ++off;
            }
        }
        CHECK(off == 0);
    }
} // namespace

TEST_CASE("mesh generators: every shape at its defaults is well formed")
{
    SUBCASE("box")
    {
        check_well_formed(shapes::generate(shapes::box{}));
    }
    SUBCASE("capsule")
    {
        check_well_formed(shapes::generate(shapes::capsule{}));
    }
    SUBCASE("circle")
    {
        check_well_formed(shapes::generate(shapes::circle{}));
    }
    SUBCASE("cubed sphere")
    {
        check_well_formed(shapes::generate(shapes::cubed_sphere{}));
    }
    SUBCASE("cylinder")
    {
        check_well_formed(shapes::generate(shapes::cylinder{}));
    }
    SUBCASE("cone")
    {
        check_well_formed(shapes::generate(shapes::cone()));
    }
    SUBCASE("plane")
    {
        check_well_formed(shapes::generate(shapes::plane{}));
    }
    SUBCASE("ring")
    {
        check_well_formed(shapes::generate(shapes::ring{}));
    }
    SUBCASE("sphere")
    {
        check_well_formed(shapes::generate(shapes::sphere{}));
    }
    SUBCASE("torus")
    {
        check_well_formed(shapes::generate(shapes::torus{}));
    }
    SUBCASE("platonic solids")
    {
        check_well_formed(shapes::generate(shapes::tetrahedron()));
        check_well_formed(shapes::generate(shapes::octahedron()));
        check_well_formed(shapes::generate(shapes::dodecahedron()));
        check_well_formed(shapes::generate(shapes::icosahedron()));
    }
}

TEST_CASE("mesh generators: shapes at other sizes and segment counts are well formed")
{
    check_well_formed(shapes::generate(shapes::box{0.5f, 3.0f, 2.0f, 3, 1, 4}));
    check_well_formed(shapes::generate(shapes::capsule{0.25f, 2.0f, 1, 3}));
    check_well_formed(shapes::generate(shapes::circle{2.0f, 3, 0.0f, core::math::pi}));
    check_well_formed(shapes::generate(shapes::cubed_sphere{1}));
    check_well_formed(shapes::generate(shapes::cylinder{0.5f, 2.0f, 3.0f, 3, 4, true}));
    check_well_formed(shapes::generate(shapes::plane{3.0f, 0.5f, 7, 1}));
    check_well_formed(shapes::generate(shapes::ring{0.25f, 2.0f, 5, 3, 0.5f, core::math::pi}));
    check_well_formed(shapes::generate(shapes::sphere{2, 3}));
    check_well_formed(shapes::generate(shapes::torus{2.0f, 0.25f, 3, 5, core::math::pi}));
    check_well_formed(shapes::generate(shapes::icosahedron(3.0f, 2)));
}

TEST_CASE("mesh generators: zero segment counts are raised to the fewest that build a valid shape")
{
    check_well_formed(shapes::generate(shapes::box{1.0f, 1.0f, 1.0f, 0, 0, 0}));
    check_well_formed(shapes::generate(shapes::capsule{0.5f, 1.0f, 0, 0}));
    check_well_formed(shapes::generate(shapes::circle{1.0f, 0}));
    check_well_formed(shapes::generate(shapes::cubed_sphere{0}));
    check_well_formed(shapes::generate(shapes::cylinder{1.0f, 1.0f, 1.0f, 0, 0}));
    check_well_formed(shapes::generate(shapes::cone(1.0f, 1.0f, 0, 0)));
    check_well_formed(shapes::generate(shapes::plane{1.0f, 1.0f, 0, 0}));
    check_well_formed(shapes::generate(shapes::ring{0.5f, 1.0f, 0, 0}));
    check_well_formed(shapes::generate(shapes::sphere{0, 0}));
    check_well_formed(shapes::generate(shapes::torus{1.0f, 0.4f, 0, 0}));

    // Each raised count builds and names the same geometry as the minimum it is raised to.
    const auto same = [](const auto& raised, const auto& minimum)
    {
        CHECK(shapes::cache_key(raised) == shapes::cache_key(minimum));
        const assets::mesh_data a = shapes::generate(raised);
        const assets::mesh_data b = shapes::generate(minimum);
        CHECK(a.vertex_bytes == b.vertex_bytes);
        CHECK(a.indices == b.indices);
    };
    same(shapes::capsule{0.5f, 1.0f, 0, 0}, shapes::capsule{0.5f, 1.0f, 1, 3});
    same(shapes::circle{1.0f, 0}, shapes::circle{1.0f, 3});
    same(shapes::cubed_sphere{0}, shapes::cubed_sphere{1});
    same(shapes::cylinder{1.0f, 2.0f, 1.0f, 0, 0}, shapes::cylinder{1.0f, 2.0f, 1.0f, 3, 1});
    same(shapes::plane{1.0f, 1.0f, 0, 0}, shapes::plane{1.0f, 1.0f, 1, 1});
    same(shapes::ring{0.5f, 1.0f, 0, 0}, shapes::ring{0.5f, 1.0f, 3, 1});
    same(shapes::sphere{0, 1}, shapes::sphere{2, 3});
    same(shapes::torus{1.0f, 0.4f, 0, 0}, shapes::torus{1.0f, 0.4f, 3, 3});
}

TEST_CASE("mesh generators: a box has a grid of vertices per face and the extents it was asked for")
{
    const assets::mesh_data unit = shapes::generate(shapes::box{});
    CHECK(records_of(unit).size() == 24);
    CHECK(unit.indices.size() == 36);

    // Faces of 2x1 (front, back), 3x1 (sides) and 2x3 (top, bottom) segments.
    const assets::mesh_data box = shapes::generate(shapes::box{2.0f, 4.0f, 6.0f, 2, 1, 3});
    CHECK(records_of(box).size() == 2 * (3 * 2 + 4 * 2 + 3 * 4));
    CHECK(box.indices.size() == 6 * 2 * (2 * 1 + 3 * 1 + 2 * 3));
    const core::math::aabb bounds = bounds_of(box);
    CHECK(bounds.min == core::math::vec3{-1.0f, -2.0f, -3.0f});
    CHECK(bounds.max == core::math::vec3{1.0f, 2.0f, 3.0f});

    // Segment counts below one are raised to one.
    const assets::mesh_data clamped = shapes::generate(shapes::box{1.0f, 1.0f, 1.0f, 0, 0, 0});
    CHECK(records_of(clamped).size() == 24);
}

TEST_CASE("mesh generators: a plane is a flat grid facing +z")
{
    const assets::mesh_data plane = shapes::generate(shapes::plane{4.0f, 2.0f, 4, 2});
    const std::vector<record> vertices = records_of(plane);
    CHECK(vertices.size() == 5 * 3);
    CHECK(plane.indices.size() == 4 * 2 * 6);
    for (const record& vertex : vertices)
    {
        CHECK(vertex.pos.z == 0.0f);
        CHECK(vertex.normal == core::math::vec3{0.0f, 0.0f, 1.0f});
    }
    const core::math::aabb bounds = bounds_of(plane);
    CHECK(bounds.min == core::math::vec3{-2.0f, -1.0f, 0.0f});
    CHECK(bounds.max == core::math::vec3{2.0f, 1.0f, 0.0f});
}

TEST_CASE("mesh generators: a cylinder's side wall has its top radius at the top and meets its caps")
{
    const float half_height = 1.5f;
    const assets::mesh_data mesh = shapes::generate(shapes::cylinder{0.5f, 2.0f, 2.0f * half_height, 8, 3});
    check_well_formed(mesh);

    // Every vertex at the top lies within the top radius, every vertex at the bottom on or within the bottom
    // radius, and both rims are reached.
    float top_reach = 0.0f;
    float bottom_reach = 0.0f;
    for (const record& vertex : records_of(mesh))
    {
        const float reach = std::sqrt(vertex.pos.x * vertex.pos.x + vertex.pos.z * vertex.pos.z);
        if (std::abs(vertex.pos.y - half_height) < 1.0e-5f)
        {
            top_reach = std::max(top_reach, reach);
        }
        else if (std::abs(vertex.pos.y + half_height) < 1.0e-5f)
        {
            bottom_reach = std::max(bottom_reach, reach);
        }
    }
    CHECK(top_reach == doctest::Approx(0.5f).epsilon(1.0e-4));
    CHECK(bottom_reach == doctest::Approx(2.0f).epsilon(1.0e-4));

    // A cone has its apex at the top, its base at the bottom, and side normals that face upwards.
    const assets::mesh_data cone = shapes::generate(shapes::cone(1.0f, 2.0f));
    check_well_formed(cone);
    std::size_t wide_top = 0;
    std::size_t downward_side = 0;
    for (const record& vertex : records_of(cone))
    {
        const float reach = std::sqrt(vertex.pos.x * vertex.pos.x + vertex.pos.z * vertex.pos.z);
        if (vertex.pos.y > 0.999f && reach > 1.0e-5f)
        {
            ++wide_top;
        }
        // The side wall's normals are the only ones neither straight up nor straight down.
        if (std::abs(vertex.normal.y) < 0.999f && vertex.normal.y <= 0.0f)
        {
            ++downward_side;
        }
    }
    CHECK(wide_top == 0);
    CHECK(downward_side == 0);
    const core::math::aabb bounds = bounds_of(cone);
    CHECK(bounds.min.y == doctest::Approx(-1.0f));
    CHECK(bounds.max.y == doctest::Approx(1.0f));
}

TEST_CASE("mesh generators: the sphere-like shapes lie on their sphere")
{
    const assets::mesh_data sphere = shapes::generate(shapes::sphere{8, 16});
    CHECK(records_of(sphere).size() == 9 * 17);
    CHECK(sphere.indices.size() == 8 * 16 * 6);
    check_on_sphere(sphere, 1.0f);

    check_on_sphere(shapes::generate(shapes::cubed_sphere{4}), 1.0f);
    check_on_sphere(shapes::generate(shapes::icosahedron(2.5f, 1)), 2.5f);
    check_on_sphere(shapes::generate(shapes::octahedron(0.5f, 2)), 0.5f);
}

TEST_CASE("mesh generators: cache keys tell shapes apart and repeat for equal ones")
{
    CHECK(shapes::cache_key(shapes::box{}) == shapes::cache_key(shapes::box{}));
    CHECK(shapes::cache_key(shapes::box{}) != shapes::cache_key(shapes::box{2.0f}));
    CHECK(shapes::cache_key(shapes::box{1.0f, 1.0f, 1.0f, 2, 1, 1}) !=
          shapes::cache_key(shapes::box{1.0f, 1.0f, 1.0f, 1, 2, 1}));
    // A segment count the generator raises names the same geometry as the count it is raised to.
    CHECK(shapes::cache_key(shapes::box{1.0f, 1.0f, 1.0f, 0, 0, 0}) == shapes::cache_key(shapes::box{}));
    CHECK(shapes::cache_key(shapes::sphere{8, 16}) != shapes::cache_key(shapes::sphere{16, 8}));
    CHECK(shapes::cache_key(shapes::icosahedron(1.0f, 1)) != shapes::cache_key(shapes::icosahedron(1.0f, 2)));
    CHECK(shapes::cache_key(shapes::icosahedron()) != shapes::cache_key(shapes::octahedron()));
    CHECK(shapes::cache_key(shapes::plane{}) != shapes::cache_key(shapes::circle{}));
    CHECK(shapes::cache_key(shapes::cylinder{}) != shapes::cache_key(shapes::cone()));
}

TEST_CASE("mesh generators: a cache key builds the geometry it names again")
{
    const auto same_geometry = [](const std::string& key, const assets::mesh_data& expected)
    {
        CAPTURE(key);
        const std::optional<assets::mesh_data> rebuilt = shapes::generate_from_cache_key(key);
        REQUIRE(rebuilt.has_value());
        CHECK(rebuilt->vertex_bytes == expected.vertex_bytes);
        CHECK(rebuilt->indices == expected.indices);
    };
    const auto check_shape = [&same_geometry](const auto& shape)
    { same_geometry(shapes::cache_key(shape), shapes::generate(shape)); };

    check_shape(shapes::box{});
    check_shape(shapes::box{2.5f, 0.125f, 1e-3f, 3, 1, 2});
    check_shape(shapes::capsule{0.3f, 1.7f, 4, 9});
    check_shape(shapes::circle{2.0f, 7, 0.25f, 1.5f});
    check_shape(shapes::cubed_sphere{5});
    check_shape(shapes::cylinder{});
    check_shape(shapes::cone(0.5f, 2.0f, 12, 3));
    check_shape(shapes::cylinder{1.0f, 0.5f, 3.0f, 8, 2, true});
    check_shape(shapes::plane{.width = 30.0f, .height = 30.0f});
    check_shape(shapes::ring{0.25f, 1.25f, 9, 2, -0.5f, 3.0f});
    check_shape(shapes::sphere{});
    check_shape(shapes::sphere{8, 16});
    check_shape(shapes::torus{2.0f, 0.1f, 5, 30, 4.0f});
}

TEST_CASE("mesh generators: a key no generator spells builds nothing")
{
    CHECK_FALSE(shapes::generate_from_cache_key("").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("sphere").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("unit_cube").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("teapot:1:position_uv_normal_tangent").has_value());
    // The wrong vertex record, a parameter missing or extra, a stray character.
    CHECK_FALSE(shapes::generate_from_cache_key("sphere:8x16:position_uv_normal").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("sphere:8:position_uv_normal_tangent").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("sphere:8x16x2:position_uv_normal_tangent").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("sphere:8x16q:position_uv_normal_tangent").has_value());
    // A key spelled differently from what cache_key writes for the same shape: a raised count, extra zeros.
    CHECK_FALSE(shapes::generate_from_cache_key("sphere:1x16:position_uv_normal_tangent").has_value());
    CHECK_FALSE(shapes::generate_from_cache_key("plane:1.0x1:1x1:position_uv_normal_tangent").has_value());
    // A polyhedron's key only digests its base tables.
    CHECK_FALSE(shapes::generate_from_cache_key(shapes::cache_key(shapes::icosahedron())).has_value());
}
