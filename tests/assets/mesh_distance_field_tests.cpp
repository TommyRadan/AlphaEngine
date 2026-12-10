// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <random>
#include <string_view>
#include <vector>

#include <assets/bvh.hpp>
#include <assets/cluster_hierarchy.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_distance_field.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <core/math/math.hpp>

namespace
{
    namespace math = core::math;

    constexpr float density = 16.0f;

    assets::distance_field_options options()
    {
        assets::distance_field_options result;
        result.voxels_per_unit = density;
        result.max_samples = 64;
        return result;
    }

    // The exact distance to a unit sphere, clamped to the field's band.
    float sphere_distance(const math::vec3& p, float band)
    {
        return std::clamp(math::length(p) - 1.0f, -band, band);
    }

    // The exact distance to the unit cube centred on the origin.
    float box_distance(const math::vec3& p, float band)
    {
        const math::vec3 q{std::fabs(p.x) - 0.5f, std::fabs(p.y) - 0.5f, std::fabs(p.z) - 0.5f};
        const math::vec3 outside{std::max(q.x, 0.0f), std::max(q.y, 0.0f), std::max(q.z, 0.0f)};
        const float inside = std::min(std::max({q.x, q.y, q.z}), 0.0f);
        return std::clamp(math::length(outside) + inside, -band, band);
    }

    // Random points of the field's grid, away from its outer samples.
    std::vector<math::vec3> points_in(const assets::mesh_distance_field& field, std::size_t count)
    {
        std::mt19937 random{1234u};
        const math::aabb box = field.grid_bounds();
        std::uniform_real_distribution<float> x{box.min.x, box.max.x};
        std::uniform_real_distribution<float> y{box.min.y, box.max.y};
        std::uniform_real_distribution<float> z{box.min.z, box.max.z};
        std::vector<math::vec3> points;
        for (std::size_t i = 0; i < count; ++i)
        {
            points.push_back(math::vec3{x(random), y(random), z(random)});
        }
        return points;
    }

    std::string_view as_view(const std::vector<std::byte>& bytes)
    {
        return std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
} // namespace

TEST_CASE("mesh distance field: a sphere's field is its distance within a voxel, signed inside")
{
    const assets::mesh_data sphere = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    const std::optional<assets::mesh_distance_field> field = assets::build_mesh_distance_field(sphere, options());
    REQUIRE(field.has_value());
    CHECK(field->voxel_size == doctest::Approx(1.0f / density));
    CHECK(field->band == doctest::Approx(4.0f / density));
    // The grid covers the bounds and the band around them.
    const math::aabb grid = field->grid_bounds();
    CHECK(grid.min.x <= -1.0f - field->band + 1e-4f);
    CHECK(grid.max.x >= 1.0f + field->band - 1e-4f);

    for (const math::vec3& p : points_in(*field, 2000))
    {
        CAPTURE(p.x);
        CAPTURE(p.y);
        CAPTURE(p.z);
        CHECK(std::fabs(field->distance_at(p) - sphere_distance(p, field->band)) <= field->voxel_size);
    }
    CHECK(field->distance_at(math::vec3{0.0f, 0.0f, 0.0f}) == doctest::Approx(-field->band).epsilon(0.01));
    CHECK(field->distance_at(math::vec3{0.0f, 0.0f, 0.9f}) < 0.0f);
    CHECK(field->distance_at(math::vec3{0.0f, 0.0f, 1.1f}) > 0.0f);
    // Off the grid the distance grows with the way to it.
    CHECK(field->distance_at(math::vec3{5.0f, 0.0f, 0.0f}) > 3.0f);
}

TEST_CASE("mesh distance field: a box's field is its distance within a voxel, edges and corners included")
{
    const assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{});
    const std::optional<assets::mesh_distance_field> field = assets::build_mesh_distance_field(box, options());
    REQUIRE(field.has_value());
    for (const math::vec3& p : points_in(*field, 2000))
    {
        CAPTURE(p.x);
        CAPTURE(p.y);
        CAPTURE(p.z);
        CHECK(std::fabs(field->distance_at(p) - box_distance(p, field->band)) <= field->voxel_size);
    }
    // Exactly on the grid's samples too.
    const std::array<uint32_t, 3> counts = field->sample_counts();
    for (uint32_t z = 0; z < counts[2]; z += 3)
    {
        for (uint32_t y = 0; y < counts[1]; y += 3)
        {
            for (uint32_t x = 0; x < counts[0]; x += 3)
            {
                const math::vec3 p =
                    field->origin +
                    math::vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} * field->voxel_size;
                // The quantisation's step, half a step of rounding either way.
                CHECK(std::fabs(field->sample(x, y, z) - box_distance(p, field->band)) <= field->band / 255.0f + 1e-4f);
            }
        }
    }
}

TEST_CASE("mesh distance field: only the bricks the surface passes near keep their samples")
{
    // A small box in a large grid: most bricks are far from it.
    assets::mesh_data box = assets::mesh_generators::generate(assets::mesh_generators::box{});
    std::vector<assets::bvh_triangle> triangles;
    for (std::size_t i = 0; i + 2 < box.indices.size(); i += 3)
    {
        const auto at = [&](uint32_t v)
        {
            math::vec3 p{};
            std::memcpy(&p, box.vertex_bytes.data() + static_cast<std::size_t>(v) * box.vertex_stride, sizeof(p));
            return p;
        };
        triangles.push_back({at(box.indices[i]), at(box.indices[i + 1]), at(box.indices[i + 2])});
    }
    const math::aabb bounds{math::vec3{-4.0f, -4.0f, -4.0f}, math::vec3{4.0f, 4.0f, 4.0f}};
    const std::optional<assets::mesh_distance_field> field = assets::build_distance_field(triangles, bounds, options());
    REQUIRE(field.has_value());
    const std::size_t bricks = field->brick_table.size();
    REQUIRE(bricks == static_cast<std::size_t>(field->bricks[0]) * field->bricks[1] * field->bricks[2]);
    CHECK(field->kept_bricks() > 0);
    CHECK(field->kept_bricks() * 8 < bricks);
    CHECK(field->samples.size() == field->kept_bricks() * assets::distance_field_brick_size);
    std::size_t uniform = 0;
    for (const uint32_t entry : field->brick_table)
    {
        if ((entry & assets::distance_field_uniform_brick) != 0)
        {
            ++uniform;
            // A far brick is all outside: the band's distance.
            CHECK(assets::dequantize_distance(static_cast<uint8_t>(entry & 0xffu), field->band) ==
                  doctest::Approx(field->band));
        }
        else
        {
            CHECK(entry < field->kept_bricks());
        }
    }
    CHECK(uniform + field->kept_bricks() == bricks);
    // The distances still read right across kept and uniform bricks.
    for (const math::vec3& p : points_in(*field, 500))
    {
        CHECK(std::fabs(field->distance_at(p) - box_distance(p, field->band)) <= field->voxel_size);
    }
}

TEST_CASE("mesh distance field: a brick's shared border samples agree with the next brick's")
{
    const assets::mesh_data sphere = assets::mesh_generators::generate(assets::mesh_generators::sphere{16, 32});
    const std::optional<assets::mesh_distance_field> field = assets::build_mesh_distance_field(sphere, options());
    REQUIRE(field.has_value());
    REQUIRE(field->bricks[0] > 1);
    // Sample x = 7 is the last of brick 0 and the first of brick 1; read
    // both bricks' copies straight from their samples.
    const auto stored = [&](uint32_t bx, uint32_t by, uint32_t bz, uint32_t lx, uint32_t ly, uint32_t lz)
    {
        const uint32_t entry =
            field->brick_table[(static_cast<std::size_t>(bz) * field->bricks[1] + by) * field->bricks[0] + bx];
        if ((entry & assets::distance_field_uniform_brick) != 0)
        {
            return static_cast<uint8_t>(entry & 0xffu);
        }
        return field->samples[static_cast<std::size_t>(entry) * assets::distance_field_brick_size +
                              (static_cast<std::size_t>(lz) * 8 + ly) * 8 + lx];
    };
    for (uint32_t by = 0; by < field->bricks[1]; ++by)
    {
        for (uint32_t bz = 0; bz < field->bricks[2]; ++bz)
        {
            for (uint32_t l = 0; l < 8; ++l)
            {
                const uint32_t left =
                    field->brick_table[(static_cast<std::size_t>(bz) * field->bricks[1] + by) * field->bricks[0]];
                const uint32_t right =
                    field->brick_table[(static_cast<std::size_t>(bz) * field->bricks[1] + by) * field->bricks[0] + 1];
                if ((left & assets::distance_field_uniform_brick) != 0 ||
                    (right & assets::distance_field_uniform_brick) != 0)
                {
                    continue;
                }
                CHECK(stored(0, by, bz, 7, l, 3) == stored(1, by, bz, 0, l, 3));
            }
        }
    }
}

TEST_CASE("mesh distance field: the field does not depend on the order of the indices")
{
    const assets::mesh_data original = assets::mesh_generators::generate(assets::mesh_generators::sphere{16, 32});
    assets::mesh_data optimised = original;
    assets::optimize_mesh(optimised);
    assets::build_clusters(optimised);
    assets::build_cluster_hierarchy(optimised);
    REQUIRE(optimised.indices != original.indices);
    const std::optional<assets::mesh_distance_field> a = assets::build_mesh_distance_field(original, options());
    const std::optional<assets::mesh_distance_field> b = assets::build_mesh_distance_field(optimised, options());
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(*a == *b);
}

TEST_CASE("mesh distance field: the full level leaves out the coarser levels and clusters")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{16, 32});
    const std::size_t full = mesh.indices.size();
    CHECK(assets::full_level_index_count(mesh) == full);
    assets::generate_lods(mesh);
    REQUIRE(!mesh.lods.empty());
    CHECK(assets::full_level_index_count(mesh) == mesh.lods.front().index_count);

    assets::mesh_data clustered = assets::mesh_generators::generate(assets::mesh_generators::sphere{32, 64});
    const std::size_t clustered_full = clustered.indices.size();
    assets::build_clusters(clustered);
    assets::build_cluster_hierarchy(clustered);
    REQUIRE(clustered.indices.size() > clustered_full);
    CHECK(assets::full_level_index_count(clustered) == clustered_full);
}

TEST_CASE("mesh distance field: quantisation keeps the band's ends and clamps past them")
{
    CHECK(assets::quantize_distance(-2.0f, 1.0f) == 0);
    CHECK(assets::quantize_distance(5.0f, 1.0f) == 255);
    CHECK(assets::dequantize_distance(0, 1.0f) == doctest::Approx(-1.0f));
    CHECK(assets::dequantize_distance(255, 1.0f) == doctest::Approx(1.0f));
    for (int step = -100; step <= 100; ++step)
    {
        const float d = static_cast<float>(step) / 100.0f;
        CHECK(std::fabs(assets::dequantize_distance(assets::quantize_distance(d, 1.0f), 1.0f) - d) <=
              1.0f / 255.0f + 1e-6f);
    }
}

TEST_CASE("mesh distance field: geometry without triangles has no field")
{
    assets::mesh_data empty;
    CHECK_FALSE(assets::build_mesh_distance_field(empty).has_value());
    CHECK_FALSE(assets::build_distance_field({}, math::aabb{}).has_value());
}

TEST_CASE("bvh: the nearest triangle and the crossings match a brute-force search")
{
    const assets::mesh_data sphere = assets::mesh_generators::generate(assets::mesh_generators::sphere{8, 16});
    std::vector<assets::bvh_triangle> triangles;
    for (std::size_t i = 0; i + 2 < sphere.indices.size(); i += 3)
    {
        const auto at = [&](uint32_t v)
        {
            math::vec3 p{};
            std::memcpy(&p, sphere.vertex_bytes.data() + static_cast<std::size_t>(v) * sphere.vertex_stride, sizeof(p));
            return p;
        };
        triangles.push_back({at(sphere.indices[i]), at(sphere.indices[i + 1]), at(sphere.indices[i + 2])});
    }
    const assets::bvh tree = assets::build_bvh(triangles);
    std::mt19937 random{7u};
    std::uniform_real_distribution<float> coordinate{-2.0f, 2.0f};
    for (int i = 0; i < 200; ++i)
    {
        const math::vec3 p{coordinate(random), coordinate(random), coordinate(random)};
        float brute = 1e30f;
        for (const assets::bvh_triangle& t : triangles)
        {
            brute = std::min(brute, math::length(assets::closest_point_on_triangle(t, p) - p));
        }
        const std::optional<assets::bvh_nearest> nearest = assets::nearest_bvh(tree, triangles, p, 100.0f);
        REQUIRE(nearest.has_value());
        CHECK(nearest->distance == doctest::Approx(brute).epsilon(1e-5));
        // A search radius short of the surface finds nothing.
        CHECK_FALSE(assets::nearest_bvh(tree, triangles, p, brute * 0.5f).has_value());
        // A closed surface is crossed an odd number of times from inside.
        const uint32_t crossings =
            assets::count_bvh_crossings(tree, triangles, p, math::normalize(math::vec3{0.31f, 0.83f, 0.46f}));
        const bool inside = math::length(p) < 0.9f;
        const bool outside = math::length(p) > 1.0f;
        if (inside)
        {
            CHECK(crossings % 2 == 1);
        }
        if (outside)
        {
            CHECK(crossings % 2 == 0);
        }
    }
}

TEST_CASE("mesh distance field: a cooked model carries its fields, and a primitive without one reads without")
{
    assets::gltf_document document;
    document.identity = "gltf:field.glb";
    document.primitives.resize(2);
    assets::gltf_primitive& primitive = document.primitives[0];
    primitive.key = document.identity + "#mesh0/0";
    primitive.geometry = assets::mesh_generators::generate(assets::mesh_generators::box{});
    primitive.geometry.distance_field = assets::build_mesh_distance_field(primitive.geometry, options());
    REQUIRE(primitive.geometry.distance_field.has_value());
    assets::gltf_primitive& bare = document.primitives[1];
    bare.key = document.identity + "#mesh1/0";
    bare.geometry = assets::mesh_generators::generate(assets::mesh_generators::box{});

    const std::vector<std::byte> bytes = assets::write_cooked_model(document, {});
    const assets::gltf_document read = assets::read_cooked_model(as_view(bytes), "field.glb", {});
    REQUIRE(read.primitives.size() == 2);
    REQUIRE(read.primitives[0].geometry.distance_field.has_value());
    CHECK(*read.primitives[0].geometry.distance_field == *primitive.geometry.distance_field);
    CHECK_FALSE(read.primitives[1].geometry.distance_field.has_value());

    // A loose build of the same geometry is the field the model carries.
    const std::optional<assets::mesh_distance_field> loose =
        assets::build_mesh_distance_field(read.primitives[0].geometry, options());
    REQUIRE(loose.has_value());
    CHECK(*loose == *read.primitives[0].geometry.distance_field);
}
