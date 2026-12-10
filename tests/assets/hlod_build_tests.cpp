// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <assets/hlod_build.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/vertex.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace
{
    std::string sphere_key()
    {
        return assets::mesh_generators::cache_key(assets::mesh_generators::sphere{.stacks = 16, .slices = 32});
    }

    std::size_t sphere_triangles()
    {
        return assets::mesh_generators::generate_from_cache_key(sphere_key())->indices.size() / 3;
    }

    // A node entry of a scene file: a mesh of the sphere at @p x, with @p extra fields after the components.
    std::string mesh_node(int id, float x, const std::string& material, const std::string& extra = {})
    {
        return R"({"id": )" + std::to_string(id) + R"(, "name": "n", "parent": null, "active": true,
            "transform": {"position": [)" +
               std::to_string(x) + R"(, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
               sphere_key() + R"(", "material": )" + material + "}}" + extra + "]}";
    }

    std::string scene(const std::string& nodes)
    {
        return R"({"format": "alphaengine.scene", "version": 3, "nodes": [)" + nodes + "]}";
    }

    // Generates each procedural shape once and keeps it, as the cook does.
    const assets::mesh_data* generate(const std::string& reference, const std::string& /*guid*/)
    {
        static std::map<std::string, std::optional<assets::mesh_data>> generated;
        auto [entry, inserted] = generated.try_emplace(reference);
        if (inserted)
        {
            entry->second = assets::mesh_generators::generate_from_cache_key(reference);
        }
        return entry->second ? &*entry->second : nullptr;
    }

    constexpr const char* k_red = R"({"type": "standard", "fields": {"base_color": [1, 0, 0, 1]}})";
    constexpr const char* k_blue = R"({"type": "standard", "fields": {"base_color": [0, 0, 1, 1]}})";
} // namespace

TEST_CASE("hlod build: a cell's static meshes merge in world space into one mesh with fewer triangles")
{
    // Two spheres 10 m apart, one under a parent that moves it up 5 m; an inactive one, a dynamic body and a
    // prefab entry are left out.
    const std::string text =
        scene(mesh_node(1, -5.0f, k_red) + "," +
              R"({"id": 2, "name": "up", "parent": null, "active": true,
            "transform": {"position": [0, 0, 5], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}},)" +
              R"({"id": 3, "name": "n", "parent": 2, "active": true,
            "transform": {"position": [5, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
              sphere_key() + R"(", "material": )" + std::string{k_blue} + "}}]}," +
              R"({"id": 4, "name": "off", "parent": null, "active": false,
            "transform": {"position": [50, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
              sphere_key() + R"("}}]},)" + mesh_node(5, 80.0f, k_red, R"(, {"type": "rigidbody", "fields": {}})") +
              "," + mesh_node(6, -1.0f, k_red, R"(, {"type": "rigidbody", "fields": {"type": "static"}})") + "," +
              R"({"id": 7, "parent": null, "prefab": "props/rock.prefab.json"})");

    std::string error;
    const std::optional<assets::cell_hlod> hlod = assets::build_cell_hlod(text, generate, {}, {}, &error);
    REQUIRE_MESSAGE(hlod.has_value(), error);
    CHECK(hlod->source_triangles == 3 * sphere_triangles());
    CHECK(hlod->mesh.indices.size() / 3 < hlod->source_triangles);
    CHECK(hlod->mesh.indices.size() >= 3);
    CHECK(hlod->mesh.format == assets::vertex_format::position_uv_normal_tangent);
    REQUIRE(hlod->mesh.bounds.has_value());
    // The unit spheres at x = -5, -1 and (5, 0, 5): nothing of the left-out ones at x = 50 and 80.
    CHECK(hlod->mesh.bounds->min.x == doctest::Approx(-6.0f).epsilon(0.05));
    CHECK(hlod->mesh.bounds->max.x == doctest::Approx(6.0f).epsilon(0.05));
    CHECK(hlod->mesh.bounds->max.z == doctest::Approx(6.0f).epsilon(0.05));
    // Two red spheres and a blue one, by triangles.
    CHECK(hlod->base_color.x == doctest::Approx(2.0f / 3.0f));
    CHECK(hlod->base_color.y == doctest::Approx(0.0f));
    CHECK(hlod->base_color.z == doctest::Approx(1.0f / 3.0f));
}

TEST_CASE("hlod build: an albedo map's mean colour tints its material's base colour")
{
    const std::string text = scene(mesh_node(
        1,
        0.0f,
        R"({"type": "standard", "fields": {"base_color": [1, 1, 1, 1], "albedo_map": {"guid": "x", "path": "t.png"}}})"));
    std::string asked;
    const assets::hlod_color_loader colors = [&asked](const std::string& path,
                                                      const std::string&) -> std::optional<core::math::vec4>
    {
        asked = path;
        return core::math::vec4{0.5f, 0.25f, 1.0f, 1.0f};
    };
    const std::optional<assets::cell_hlod> hlod = assets::build_cell_hlod(text, generate, colors);
    REQUIRE(hlod.has_value());
    CHECK(asked == "t.png");
    CHECK(hlod->base_color.x == doctest::Approx(0.5f));
    CHECK(hlod->base_color.y == doctest::Approx(0.25f));
}

TEST_CASE("hlod build: a cell with nothing to merge has no HLOD, and a file that is no scene is refused")
{
    std::string error;
    CHECK_FALSE(assets::build_cell_hlod(scene(""), generate, {}, {}, &error).has_value());
    CHECK(error.empty());
    CHECK_FALSE(assets::build_cell_hlod(
                    scene(mesh_node(1, 0.0f, k_red)),
                    [](const std::string&, const std::string&) -> const assets::mesh_data* { return nullptr; },
                    {},
                    {},
                    &error)
                    .has_value());
    CHECK(error.empty());
    CHECK_FALSE(assets::build_cell_hlod(
                    R"({"format": "alphaengine.scene", "version": 5, "nodes": []})", generate, {}, {}, &error)
                    .has_value());
    CHECK_FALSE(error.empty());
}

TEST_CASE("hlod build: a mirrored mesh keeps facing outwards, its winding turned back")
{
    for (const float mirror : {1.0f, -1.0f})
    {
        CAPTURE(mirror);
        const std::string text = scene(R"({"id": 1, "name": "n", "parent": null, "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [)" +
                                       std::to_string(mirror) + R"(, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
                                       sphere_key() + R"("}}]})");
        const std::optional<assets::cell_hlod> hlod =
            assets::build_cell_hlod(text, generate, {}, assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f});
        REQUIRE(hlod.has_value());
        // Every triangle of the unit sphere but the degenerate ones at its poles faces away from its centre.
        const auto* vertices =
            reinterpret_cast<const assets::vertex_position_uv_normal_tangent*>(hlod->mesh.vertex_bytes.data());
        std::size_t outward = 0;
        const std::vector<std::uint32_t>& indices = hlod->mesh.indices;
        for (std::size_t index = 0; index + 2 < indices.size(); index += 3)
        {
            const core::math::vec3 a = vertices[indices[index]].pos;
            const core::math::vec3 b = vertices[indices[index + 1]].pos;
            const core::math::vec3 c = vertices[indices[index + 2]].pos;
            const core::math::vec3 facing = core::math::cross(b - a, c - a);
            const core::math::vec3 centre = (a + b + c) * (1.0f / 3.0f);
            outward += core::math::dot(facing, centre) > 0.0f ? 1 : 0;
        }
        CHECK(outward * 100 >= (indices.size() / 3) * 90);
    }
}

TEST_CASE("hlod build: what moves, under a moving parent, or draws transparent is left out")
{
    const std::string mesh = R"({"type": "mesh", "fields": {"mesh": ")" + sphere_key() + R"("}})";
    const std::string text = scene(
        R"({"id": 1, "name": "cart", "parent": null, "active": true,
            "components": [{"type": "rigidbody", "fields": {"type": "kinematic"}}]},
           {"id": 2, "name": "load", "parent": 1, "active": true, "components": [)" +
        mesh + R"(]},
           {"id": 3, "name": "walker", "parent": null, "active": true, "components": [)" +
        mesh +
        R"(, {"type": "character_controller", "fields": {}}]},
           {"id": 4, "name": "dancer", "parent": null, "active": true, "components": [)" +
        mesh +
        R"(, {"type": "animator", "fields": {}}]},
           {"id": 5, "name": "agent", "parent": null, "active": true, "components": [)" +
        mesh +
        R"(, {"type": "nav_agent", "fields": {}}]},
           {"id": 6, "name": "glass", "parent": null, "active": true, "components": [{"type": "mesh", "fields": {
               "mesh": ")" +
        sphere_key() + R"(", "material": {"type": "standard", "fields": {"transparent": true}}}}]},
           {"id": 7, "name": "rock", "parent": null, "active": true, "components": [)" +
        mesh + "]}");
    const std::optional<std::vector<assets::hlod_mesh>> meshes = assets::collect_hlod_meshes(text);
    REQUIRE(meshes.has_value());
    CHECK(meshes->size() == 1);
}

TEST_CASE("hlod build: a scene file of version 1 or 2 is read, and its GUID references are handed to the loader")
{
    for (const int version : {1, 2})
    {
        CAPTURE(version);
        const std::string text = R"({"format": "alphaengine.scene", "version": )" + std::to_string(version) +
                                 R"(, "nodes": [{"id": 1, "name": "n", "parent": null, "active": true,
            "components": [{"type": "mesh", "fields": {"mesh": {"guid": "00112233445566778899aabbccddeeff",
                "path": "gltf:models/old.glb#mesh0/prim0"}}}]}]})";
        const std::optional<std::vector<assets::hlod_mesh>> meshes = assets::collect_hlod_meshes(text);
        REQUIRE(meshes.has_value());
        REQUIRE(meshes->size() == 1);
        CHECK(meshes->front().reference == "gltf:models/old.glb#mesh0/prim0");
        CHECK(meshes->front().guid == "00112233445566778899aabbccddeeff");
    }
}

TEST_CASE("hlod build: the reduction is held to (0, 1] and the triangles to the cap")
{
    const std::string text = scene(mesh_node(1, 0.0f, k_red));
    for (const float reduction : {-1.0f, 0.0f, 4.0f})
    {
        CAPTURE(reduction);
        const std::optional<assets::cell_hlod> hlod =
            assets::build_cell_hlod(text, generate, {}, assets::hlod_options{.reduction = reduction});
        REQUIRE(hlod.has_value());
        CHECK(hlod->mesh.indices.size() / 3 <= hlod->source_triangles);
        CHECK(hlod->mesh.indices.size() >= 3);
    }
    const std::optional<assets::cell_hlod> capped = assets::build_cell_hlod(
        text, generate, {}, assets::hlod_options{.reduction = 1.0f, .max_error = 1.0f, .max_triangles = 64});
    REQUIRE(capped.has_value());
    CHECK(capped->mesh.indices.size() / 3 <= 128);
}

namespace
{
    // A node of a unit box at (@p x, 0, 0), its albedo map @p map, white base colour.
    std::string textured_box(int id, float x, const std::string& map)
    {
        const std::string box = assets::mesh_generators::cache_key(assets::mesh_generators::box{});
        return R"({"id": )" + std::to_string(id) + R"(, "name": "box", "parent": null, "active": true,
            "transform": {"position": [)" +
               std::to_string(x) + R"(, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [{"type": "mesh", "fields": {"mesh": ")" +
               box + R"(", "material": {"type": "standard", "fields": {"albedo_map": ")" + map +
               R"(", "roughness": 0.5, "metalness": 0.25}}}}]})";
    }

    // The texel of @p texture at @p uv, nearest.
    assets::color texel_at(const assets::image& texture, core::math::vec2 uv)
    {
        const auto x =
            static_cast<std::uint32_t>(std::clamp(uv.x, 0.0f, 0.9999f) * static_cast<float>(texture.get_width()));
        const auto y =
            static_cast<std::uint32_t>(std::clamp(uv.y, 0.0f, 0.9999f) * static_cast<float>(texture.get_height()));
        return texture.get_pixel(x, y);
    }
} // namespace

TEST_CASE("hlod build: a red-textured box and a blue-textured one bake texels that match each box")
{
    const std::string text = scene(textured_box(1, -3.0f, "red.png") + "," + textured_box(2, 3.0f, "blue.png"));
    const assets::image red{4, 4, assets::color{255, 0, 0, 255}};
    const assets::image blue{4, 4, assets::color{0, 0, 255, 255}};
    std::vector<std::string> asked;
    const assets::hlod_texture_loader textures = [&](const std::string& path,
                                                     const std::string&) -> const assets::image*
    {
        asked.push_back(path);
        return path == "red.png" ? &red : path == "blue.png" ? &blue : nullptr;
    };
    std::string error;
    const std::optional<assets::cell_hlod> hlod =
        assets::build_textured_cell_hlod(text,
                                         generate,
                                         textures,
                                         assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f},
                                         {.size = 64, .padding = 2},
                                         &error);
    REQUIRE_MESSAGE(hlod.has_value(), error);
    REQUIRE(hlod->textures.has_value());
    CHECK(hlod->textures->base_color.get_width() == 64);
    CHECK(std::find(asked.begin(), asked.end(), "red.png") != asked.end());
    // Half red, half blue on average.
    CHECK(hlod->base_color.x == doctest::Approx(0.5f));
    CHECK(hlod->base_color.z == doctest::Approx(0.5f));

    // At each triangle's centre, the baked texel is the colour of the box the triangle belongs to, by its side.
    REQUIRE(hlod->mesh.format == assets::vertex_format::position_uv_normal_tangent);
    std::vector<assets::vertex_position_uv_normal_tangent> records(hlod->mesh.vertex_bytes.size() /
                                                                   sizeof(assets::vertex_position_uv_normal_tangent));
    std::memcpy(records.data(), hlod->mesh.vertex_bytes.data(), hlod->mesh.vertex_bytes.size());
    std::size_t red_triangles = 0;
    std::size_t blue_triangles = 0;
    for (std::size_t t = 0; t + 2 < hlod->mesh.indices.size(); t += 3)
    {
        const auto& a = records[hlod->mesh.indices[t]];
        const auto& b = records[hlod->mesh.indices[t + 1]];
        const auto& c = records[hlod->mesh.indices[t + 2]];
        const float x = (a.pos.x + b.pos.x + c.pos.x) / 3.0f;
        const core::math::vec2 uv = (a.uv + b.uv + c.uv) / 3.0f;
        const assets::color baked = texel_at(hlod->textures->base_color, uv);
        CAPTURE(x);
        if (x < 0.0f)
        {
            CHECK(baked.r == 255);
            CHECK(baked.b == 0);
            ++red_triangles;
        }
        else
        {
            CHECK(baked.r == 0);
            CHECK(baked.b == 255);
            ++blue_triangles;
        }
        // The flat faces bake the HLOD's own normal, and the material's roughness and metalness.
        const assets::color normal = texel_at(hlod->textures->normal, uv);
        CHECK(normal.b >= 250);
        const assets::color orm = texel_at(hlod->textures->orm, uv);
        CHECK(orm.g == 128);
        CHECK(orm.b == 64);
    }
    CHECK(red_triangles == 12);
    CHECK(blue_triangles == 12);
}

TEST_CASE("hlod build: the same inputs bake the same textures")
{
    const std::string text = scene(textured_box(1, -3.0f, "red.png") + "," + textured_box(2, 3.0f, "blue.png"));
    const assets::image red{4, 4, assets::color{255, 0, 0, 255}};
    const assets::hlod_texture_loader textures = [&](const std::string&, const std::string&) { return &red; };
    const auto bake = [&]
    { return assets::build_textured_cell_hlod(text, generate, textures, {}, {.size = 32, .padding = 2}); };
    const std::optional<assets::cell_hlod> first = bake();
    const std::optional<assets::cell_hlod> second = bake();
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    REQUIRE(first->textures.has_value());
    CHECK(first->mesh.vertex_bytes == second->mesh.vertex_bytes);
    CHECK(first->mesh.indices == second->mesh.indices);
    CHECK(std::memcmp(first->textures->base_color.get_pixels(),
                      second->textures->base_color.get_pixels(),
                      32 * 32 * sizeof(assets::color)) == 0);
    CHECK(std::memcmp(first->textures->normal.get_pixels(),
                      second->textures->normal.get_pixels(),
                      32 * 32 * sizeof(assets::color)) == 0);
}
