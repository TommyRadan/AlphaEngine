// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/cook.hpp>
#include <assets/cooked_model.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/foliage.hpp>
#include <assets/hlod_build.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/png_encode.hpp>
#include <assets/terrain.hpp>
#include <assets/vertex.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <tests/support/test_support.hpp>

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
                                         assets::hlod_loaders{.mesh = generate, .texture = textures},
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
    {
        return assets::build_textured_cell_hlod(
            text, assets::hlod_loaders{.mesh = generate, .texture = textures}, {}, {.size = 32, .padding = 2});
    };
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

namespace
{
    // The files a cell's scene names, by path, as a cook's loader gives them.
    struct file_set
    {
        std::map<std::string, std::vector<std::byte>> files;

        void add(const std::string& path, std::string_view text)
        {
            const auto* begin = reinterpret_cast<const std::byte*>(text.data());
            files[path] = std::vector<std::byte>(begin, begin + text.size());
        }

        assets::hlod_file_loader loader() const
        {
            return [this](const std::string& path, const std::string&) -> const std::vector<std::byte>*
            {
                const auto found = files.find(path);
                return found != files.end() ? &found->second : nullptr;
            };
        }
    };

    std::string box_key()
    {
        return assets::mesh_generators::cache_key(assets::mesh_generators::box{});
    }

    // A prefab of a root with a child drawing a unit box, red, 1 m above the root.
    constexpr const char* k_prefab = R"({"format": "alphaengine.scene", "version": 4, "nodes": [
        {"id": 1, "name": "crate", "parent": null, "active": true,
         "transform": {"position": [100, 100, 100], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]}},
        {"id": 2, "name": "body", "parent": 1, "active": true,
         "transform": {"position": [0, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
         "components": [{"type": "mesh", "fields": {"mesh": "BOX",
            "material": {"type": "standard", "fields": {"base_color": [1, 0, 0, 1]}}}}]}]})";

    std::string prefab_text()
    {
        std::string text = k_prefab;
        text.replace(text.find("BOX"), 3, box_key());
        return text;
    }

    std::optional<assets::cell_hlod> build_with(const std::string& text, const file_set& files)
    {
        const assets::image white{2, 2, assets::color{255, 255, 255, 255}};
        return assets::build_textured_cell_hlod(
            text,
            assets::hlod_loaders{.mesh = generate,
                                 .texture = [&white](const std::string&, const std::string&) { return &white; },
                                 .file = files.loader()},
            assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f},
            {.size = 32, .padding = 2});
    }
} // namespace

TEST_CASE("hlod build: a prefab instance goes into the HLOD where its entry places it, with its overrides")
{
    file_set files;
    files.add("prefabs/crate.prefab.json", prefab_text());
    // The entry's transform stands for the prefab root's: the box at (10, 0, 1), its colour overridden to blue.
    const std::string text = scene(R"({"id": 1, "name": "crate 2", "parent": null, "active": true,
        "transform": {"position": [10, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "prefab": {"guid": "abcdef00000000000000000000000001", "path": "prefabs/crate.prefab.json"},
        "overrides": [{"node": [2], "property": "mesh.material",
                       "value": {"type": "standard", "fields": {"base_color": [0, 0, 1, 1]}}}]
})");

    std::string error;
    const std::optional<assets::hlod_inputs> inputs = assets::collect_hlod_inputs(text, files.loader(), &error);
    REQUIRE_MESSAGE(inputs.has_value(), error);
    REQUIRE(inputs->meshes.size() == 1);
    CHECK(inputs->meshes[0].base_color.z == doctest::Approx(1.0f));
    CHECK(inputs->meshes[0].base_color.x == doctest::Approx(0.0f));
    // Without a file loader, and in collect_hlod_meshes, a prefab entry is left out.
    CHECK(assets::collect_hlod_inputs(text)->meshes.empty());
    CHECK(assets::collect_hlod_meshes(text)->empty());

    const std::optional<assets::cell_hlod> hlod = build_with(text, files);
    REQUIRE(hlod.has_value());
    REQUIRE(hlod->mesh.bounds.has_value());
    CHECK(hlod->mesh.bounds->min.x == doctest::Approx(9.5f));
    CHECK(hlod->mesh.bounds->max.x == doctest::Approx(10.5f));
    CHECK(hlod->mesh.bounds->min.z == doctest::Approx(0.5f));
    CHECK(hlod->base_color.z == doctest::Approx(1.0f));

    // An inactive entry, and a prefab the loader cannot give, add nothing.
    std::string inactive = text;
    inactive.replace(inactive.find(R"("active": true)"), 14, R"("active": false)");
    CHECK(assets::collect_hlod_inputs(inactive, files.loader())->meshes.empty());
    CHECK(assets::collect_hlod_inputs(text, file_set{}.loader())->meshes.empty());
}

TEST_CASE("hlod build: a mesh's hlod setting takes it in whatever moves it, or leaves it out")
{
    const std::string moving = mesh_node(1, 0.0f, k_red, R"(, {"type": "rigidbody", "fields": {}})");
    CHECK(assets::collect_hlod_meshes(scene(moving))->empty());
    std::string included = moving;
    included.replace(included.find(R"("material")"), 10, R"("hlod": "include", "material")");
    CHECK(assets::collect_hlod_meshes(scene(included))->size() == 1);
    std::string excluded = mesh_node(1, 0.0f, k_red);
    excluded.replace(excluded.find(R"("material")"), 10, R"("hlod": "exclude", "material")");
    CHECK(assets::collect_hlod_meshes(scene(excluded))->empty());
    CHECK(assets::parse_hlod_inclusion("include") == assets::hlod_inclusion::include);
    CHECK_FALSE(assets::parse_hlod_inclusion("always").has_value());
}

TEST_CASE("hlod build: a terrain goes into the HLOD as its heightfield, its splat layers baked into its texels")
{
    // A flat 3 x 3 heightmap, 20 m across at (50, 0, 0); a splat map of its second layer alone, tinted green.
    assets::heightmap heights;
    heights.resolution = 3;
    heights.samples.assign(9, 0);
    const std::vector<std::byte> raw = assets::encode_heightmap(heights, "t.r16");
    file_set files;
    files.files["terrain/t.r16"] = raw;
    const assets::image splat{2, 2, assets::color{0, 255, 0, 0}};
    const assets::image white{2, 2, assets::color{255, 255, 255, 255}};
    const std::string text = scene(R"({"id": 1, "name": "ground", "parent": null, "active": true,
        "transform": {"position": [50, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "terrain", "fields": {"heightmap": "terrain/t.r16", "splat_map": "terrain/s.png",
            "size": 20, "height_scale": 10, "layer0_color": [1, 0, 0, 1], "layer1_color": [0, 1, 0, 1],
            "layer1_albedo": "terrain/grass.png", "layer_roughness": [0.2, 0.6, 0.9, 0.9]}}]})");
    std::string error;
    const std::optional<assets::hlod_inputs> inputs = assets::collect_hlod_inputs(text, files.loader(), &error);
    REQUIRE_MESSAGE(inputs.has_value(), error);
    REQUIRE(inputs->terrains.size() == 1);
    CHECK(inputs->terrains[0].size == doctest::Approx(20.0f));
    CHECK(inputs->terrains[0].layer_albedo[1] == "terrain/grass.png");

    const std::optional<assets::cell_hlod> hlod = assets::build_textured_cell_hlod(
        text,
        assets::hlod_loaders{.mesh = generate,
                             .texture = [&](const std::string& path, const std::string&) -> const assets::image*
                             { return path == "terrain/s.png" ? &splat : &white; },
                             .file = files.loader()},
        assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f, .terrain_quads = 4},
        {.size = 32, .padding = 2});
    REQUIRE(hlod.has_value());
    REQUIRE(hlod->mesh.bounds.has_value());
    CHECK(hlod->mesh.bounds->min.x == doctest::Approx(40.0f));
    CHECK(hlod->mesh.bounds->max.x == doctest::Approx(60.0f));
    CHECK(hlod->base_color.y == doctest::Approx(1.0f));
    CHECK(hlod->base_color.x == doctest::Approx(0.0f));
    REQUIRE(hlod->textures.has_value());
    // Every baked texel is the green layer, at its roughness.
    const assets::color centre = hlod->textures->base_color.get_pixel(16, 16);
    CHECK(centre.g == 255);
    CHECK(centre.r == 0);
    CHECK(hlod->textures->orm.get_pixel(16, 16).g == 153);
}

TEST_CASE("hlod build: a foliage layer's trees go into the HLOD as crossed cards, its grass left out")
{
    file_set files;
    files.add("foliage/forest.foliage.json", R"({"format": "alphaengine.foliage_layer", "version": 1, "types": [
        {"name": "pine", "levels": [{"mesh": "gltf:models/pine.glb#mesh0/prim0"}], "height": 8,
         "color": [0, 0.5, 0, 1]},
        {"name": "grass", "levels": [{"mesh": "gltf:models/grass.glb#mesh0/prim0"}], "height": 0.5}]})");
    const std::vector<assets::foliage_instance> plants = {
        {.position = core::math::vec3{0.0f, 0.0f, 0.0f}, .yaw = 0.0f, .scale = 1.0f, .type = 0},
        {.position = core::math::vec3{20.0f, 0.0f, 0.0f}, .yaw = 0.5f, .scale = 0.5f, .type = 0},
        {.position = core::math::vec3{-30.0f, 0.0f, 0.0f}, .yaw = 0.0f, .scale = 1.0f, .type = 1}};
    files.files["foliage/forest.foliage"] = assets::encode_foliage(plants);
    const std::string text = scene(R"({"id": 1, "name": "forest", "parent": null, "active": true,
        "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "foliage", "fields": {"layer": "foliage/forest.foliage.json",
                                                      "instances": "foliage/forest.foliage"}}]})");
    std::string error;
    const std::optional<assets::hlod_inputs> inputs = assets::collect_hlod_inputs(text, files.loader(), &error);
    REQUIRE_MESSAGE(inputs.has_value(), error);
    REQUIRE(inputs->foliage.size() == 1);

    const std::optional<assets::cell_hlod> hlod = build_with(text, files);
    REQUIRE(hlod.has_value());
    // Two pines of four cards of two triangles each; the grass at x = -30 is too short to go in.
    CHECK(hlod->source_triangles == 16);
    REQUIRE(hlod->mesh.bounds.has_value());
    CHECK(hlod->mesh.bounds->min.x > -10.0f);
    CHECK(hlod->mesh.bounds->max.z == doctest::Approx(8.0f));
    CHECK(hlod->base_color.y == doctest::Approx(0.5f));
}

namespace
{
    // A PNG of 4 by 4 texels of @p color, as a file's text.
    std::string solid_png(assets::color color)
    {
        std::vector<std::uint8_t> rgba;
        for (int texel = 0; texel < 16; ++texel)
        {
            rgba.insert(rgba.end(), {color.r, color.g, color.b, color.a});
        }
        const std::vector<std::uint8_t> png = assets::encode_png_rgba8(rgba.data(), 4, 4);
        return {png.begin(), png.end()};
    }

    // Every file under @p root by its path relative to it, with its bytes.
    std::map<std::string, std::string> files_under(const std::filesystem::path& root)
    {
        std::map<std::string, std::string> files;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        {
            if (entry.is_regular_file())
            {
                files[std::filesystem::relative(entry.path(), root).generic_string()] = tests::read_file(entry.path());
            }
        }
        return files;
    }

    // A world of three cells, the first two each a textured box, the first's texture red.png and the second's
    // blue.png, the third empty.
    void write_two_cell_world(const tests::temporary_directory& source)
    {
        source.write_file("content/red.png", solid_png(assets::color{255, 0, 0, 255}));
        source.write_file("content/blue.png", solid_png(assets::color{0, 0, 255, 255}));
        source.write_file("content/world/a.scene.json", scene(textured_box(1, 2.0f, "red.png")));
        source.write_file("content/world/b.scene.json", scene(textured_box(1, 12.0f, "blue.png")));
        // A cell with nothing to merge, which gets no HLOD, from the cache or not.
        source.write_file("content/world/c.scene.json", scene(""));
        source.write_file("content/world/row.world.json", R"({"format": "alphaengine.world", "version": 1,
            "streaming": {"hlod_distance": 100}, "cells": [
            {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, -2, -2], "max": [10, 2, 2]}},
            {"name": "b", "scene": "world/b.scene.json", "bounds": {"min": [10, -2, -2], "max": [20, 2, 2]}},
            {"name": "c", "scene": "world/c.scene.json", "bounds": {"min": [20, -2, -2], "max": [30, 2, 2]}}]})");
        source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");
    }

    // Cooks @p source into @p output through @p cache.
    assets::cook_report cook_world_through(const tests::temporary_directory& source,
                                           const std::filesystem::path& output,
                                           assets::derived_data_cache& cache)
    {
        assets::cook_report report;
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), output, &report, assets::cook_options{.cache = &cache}));
        REQUIRE(report.ok());
        return report;
    }
} // namespace

TEST_CASE("hlod cook: an unchanged cell is not built again, and its files are the same bytes")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};

    const assets::cook_report first = cook_world_through(source, scratch.path() / "first", cache);
    CHECK(first.hlods == 2);
    CHECK(first.hlods_reused == 0);

    const assets::cook_report second = cook_world_through(source, scratch.path() / "second", cache);
    CHECK(second.hlods == 2);
    CHECK(second.hlods_reused == 2);
    const std::map<std::string, std::string> before = files_under(scratch.path() / "first");
    CHECK(before == files_under(scratch.path() / "second"));
    CHECK(std::any_of(before.begin(),
                      before.end(),
                      [](const auto& file) { return file.first.find("row.hlod/") != std::string::npos; }));

    // Without the cache every HLOD is built, the same bytes again.
    assets::cook_report uncached;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), scratch.path() / "uncached", &uncached));
    }
    CHECK(uncached.hlods == 2);
    CHECK(uncached.hlods_reused == 0);
    CHECK(before == files_under(scratch.path() / "uncached"));
}

TEST_CASE("hlod cook: a cell whose texture or scene changed is built again, and the other is not")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    cook_world_through(source, scratch.path() / "first", cache);
    const std::map<std::string, std::string> before = files_under(scratch.path() / "first");

    // The first cell's texture turns green: its HLOD bakes green texels, the second cell's comes from the cache.
    source.write_file("content/red.png", solid_png(assets::color{0, 255, 0, 255}));
    const assets::cook_report retextured = cook_world_through(source, scratch.path() / "retextured", cache);
    CHECK(retextured.hlods == 2);
    CHECK(retextured.hlods_reused == 1);
    const std::map<std::string, std::string> after = files_under(scratch.path() / "retextured");
    // Among the cooked KTX2 files only the source texture and the first cell's baked base colour differ: its
    // normal and roughness-metalness maps bake the same box.
    std::size_t changed_textures = 0;
    for (const auto& [path, bytes] : after)
    {
        const auto was = before.find(path);
        if (path.ends_with(".ktx2") && was != before.end() && was->second != bytes)
        {
            ++changed_textures;
        }
    }
    CHECK(changed_textures == 2);

    // The second cell's box moves: its scene changed, so it is built again, and the first's is taken.
    source.write_file("content/world/b.scene.json", scene(textured_box(1, 14.0f, "blue.png")));
    const assets::cook_report moved = cook_world_through(source, scratch.path() / "moved", cache);
    CHECK(moved.hlods == 2);
    CHECK(moved.hlods_reused == 1);

    // Nothing changed since: both are taken.
    const assets::cook_report again = cook_world_through(source, scratch.path() / "again", cache);
    CHECK(again.hlods_reused == 2);
    CHECK(files_under(scratch.path() / "moved") == files_under(scratch.path() / "again"));
}

TEST_CASE(
    "hlod cook: a texture a cell names that cannot be read is keyed as missing, so the cell is built again once it "
    "can be")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    std::filesystem::remove(source.path() / "content/red.png");
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    const assets::cook_report without = cook_world_through(source, scratch.path() / "without", cache);
    CHECK(without.hlods == 2);
    CHECK(without.hlods_reused == 0);
    CHECK(cook_world_through(source, scratch.path() / "still_without", cache).hlods_reused == 2);

    // The texture appears: the first cell's HLOD bakes it, the second's comes from the cache.
    source.write_file("content/red.png", solid_png(assets::color{255, 0, 0, 255}));
    const assets::cook_report with = cook_world_through(source, scratch.path() / "with", cache);
    CHECK(with.hlods == 2);
    CHECK(with.hlods_reused == 1);
}

namespace
{
    // A hilly terrain whose -X, -Y corner is at the origin, cut into square tiles of 10 m: its heights, the files its
    // tiles name and each tile's node, row by row from -Y, along +X.
    struct tiled_ground
    {
        assets::heightmap heights;
        file_set files;
        std::vector<std::string> tiles;
    };

    // A ground of @p side tiles a side, 8 samples each.
    tiled_ground make_tiled_ground(std::uint32_t side)
    {
        tiled_ground ground;
        ground.heights.resolution = side * 8u + 1u;
        for (std::uint32_t row = 0; row < ground.heights.resolution; ++row)
        {
            for (std::uint32_t column = 0; column < ground.heights.resolution; ++column)
            {
                ground.heights.samples.push_back(static_cast<std::uint16_t>(
                    32768.0 + 20000.0 * std::sin(0.7 * column) * std::cos(0.45 * row) + 200.0 * column));
            }
        }
        ground.files.files["terrain/ground.r16"] = assets::encode_heightmap(ground.heights, "terrain/ground.r16");
        const std::string size = std::to_string(side * 10u);
        const std::string middle = std::to_string(side * 5u);
        const std::string text =
            R"({"format": "alphaengine.scene.object", "version": 4, "guid": "0123456789abcdef0123456789abcdef",
                "order": 1, "nodes": [{"id": 1, "name": "ground", "parent": null, "active": true,
                "transform": {"position": [)" +
            middle + ", " + middle + R"(, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
                "components": [{"type": "world_object", "fields": {}},
                               {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": )" +
            size + R"(, "height_scale": 6}}]}]})";
        assets::world_layout layout;
        layout.grids = {{.name = "main", .cell_size = 10.0f}};
        std::string error;
        const std::optional<assets::streamed_objects> cut =
            assets::cut_streamed_objects(layout,
                                         {{"0123456789abcdef0123456789abcdef.object.json", text}},
                                         ground.files.loader(),
                                         "streamed",
                                         &error);
        REQUIRE_MESSAGE(cut.has_value(), error);
        REQUIRE(cut->objects.size() == static_cast<std::size_t>(side) * side);
        for (const assets::world_partition_file& made : cut->files)
        {
            ground.files.files[made.path] = made.bytes;
        }
        for (const auto& object : cut->objects)
        {
            ground.tiles.push_back(nlohmann::json::parse(object.text)["nodes"][0].dump());
        }
        return ground;
    }

    // The HLOD of a cell of @p nodes as the cook builds it, over the files of @p ground.
    assets::cell_hlod
    ground_hlod(const tiled_ground& ground, const std::string& nodes, const assets::hlod_options& options = {})
    {
        const assets::image white{2, 2, assets::color{255, 255, 255, 255}};
        std::optional<assets::cell_hlod> hlod = assets::build_textured_cell_hlod(
            scene(nodes),
            assets::hlod_loaders{.mesh = generate,
                                 .texture = [&white](const std::string&, const std::string&) -> const assets::image*
                                 { return &white; },
                                 .file = ground.files.loader()},
            options,
            {.size = 32, .padding = 2});
        REQUIRE(hlod.has_value());
        return std::move(*hlod);
    }

    // 300 small boxes over the -X, -Y tile, each with its own records along every face's seam, which the regular
    // simplifier cannot join: nodes to follow the tile's.
    std::string small_boxes()
    {
        std::string nodes;
        for (int index = 0; index < 300; ++index)
        {
            const float x = 0.5f + 0.5f * static_cast<float>(index % 18);
            const float y = 0.5f + 0.5f * static_cast<float>(index / 18);
            nodes += R"(, {"id": )" + std::to_string(100 + index) +
                     R"(, "name": "box", "parent": null, "active": true, "transform": {"position": [)" +
                     std::to_string(x) + ", " + std::to_string(y) +
                     R"(, 8], "rotation": [1, 0, 0, 0], "scale": [0.2, 0.2, 0.2]},
                 "components": [{"type": "mesh", "fields": {"mesh": ")" +
                     box_key() + R"(", "material": )" + k_red + "}}]}";
        }
        return nodes;
    }

    // The positions of @p mesh's vertices.
    std::vector<core::math::vec3> positions_of(const assets::mesh_data& mesh)
    {
        std::vector<core::math::vec3> positions(mesh.vertex_bytes.size() / mesh.vertex_stride);
        for (std::size_t vertex = 0; vertex < positions.size(); ++vertex)
        {
            std::memcpy(
                &positions[vertex], mesh.vertex_bytes.data() + vertex * mesh.vertex_stride, sizeof(positions[vertex]));
        }
        return positions;
    }

    // The heights of @p mesh's vertices along x = @p x, by their y in centimetres; the highest where there are several.
    std::map<int, float> heights_along(const assets::mesh_data& mesh, float x)
    {
        std::map<int, float> found;
        for (const core::math::vec3& position : positions_of(mesh))
        {
            if (std::abs(position.x - x) < 1e-3f)
            {
                const int y = static_cast<int>(std::lround(position.y * 100.0f));
                const auto [entry, made] = found.try_emplace(y, position.z);
                entry->second = made ? position.z : std::max(entry->second, position.z);
            }
        }
        return found;
    }
} // namespace

TEST_CASE("hlod build: neighbouring tiles of a streamed terrain give HLODs that meet along their edge")
{
    // Each tile's HLOD simplified with the default options.
    const tiled_ground ground = make_tiled_ground(2);
    // The -X, -Y tile and the +X, -Y one: the same heights along x = 10, and the whole terrain's.
    const std::map<int, float> west = heights_along(ground_hlod(ground, ground.tiles[0]).mesh, 10.0f);
    const std::map<int, float> east = heights_along(ground_hlod(ground, ground.tiles[1]).mesh, 10.0f);
    // The edge keeps every vertex the terrain's grid of quads gives it, in both tiles.
    REQUIRE(west.size() == assets::hlod_options{}.terrain_quads + 1u);
    REQUIRE(east.size() == west.size());
    const assets::terrain_heightfield whole{&ground.heights, 20.0f, 6.0f};
    std::size_t shared = 0;
    for (const auto& [y, z] : west)
    {
        CAPTURE(y);
        const auto other = east.find(y);
        if (other == east.end())
        {
            continue;
        }
        ++shared;
        CHECK(z == doctest::Approx(other->second).epsilon(1e-4));
        CHECK(z == doctest::Approx(whole.height(0.0f, static_cast<float>(y) / 100.0f - 10.0f)).epsilon(1e-3));
    }
    CHECK(shared == west.size());
}

TEST_CASE("hlod build: a streamed terrain's tile beside meshes the regular simplifier stalls on stays within the cap")
{
    const tiled_ground ground = make_tiled_ground(2);
    // The -X, -Y tile under the boxes.
    const std::size_t cap = 1500;
    const assets::cell_hlod hlod =
        ground_hlod(ground,
                    ground.tiles[0] + small_boxes(),
                    assets::hlod_options{.reduction = 1.0f, .max_error = 1.0f, .max_triangles = cap});
    CHECK(hlod.source_triangles > 2 * cap);
    CHECK(hlod.mesh.indices.size() / 3 <= cap);

    // The tile's edge along x = 10, which it shares with its +X neighbour, keeps every vertex of its grid.
    CHECK(heights_along(hlod.mesh, 10.0f).size() == assets::hlod_options{}.terrain_quads + 1u);
}

namespace
{
    // The HLOD a level above @p children, simplified as @p options ask, its textures small.
    assets::cell_hlod parent_hlod(const std::vector<const assets::cell_hlod*>& children,
                                  const assets::hlod_options& options = {})
    {
        std::optional<assets::cell_hlod> parent =
            assets::build_parent_hlod(children, options, {.size = 32, .padding = 2});
        REQUIRE(parent.has_value());
        return std::move(*parent);
    }

    // Checks that every vertex of @p part's edge, heights by place (heights_along), is on @p whole's at its height.
    void check_edge_within(const std::map<int, float>& part, const std::map<int, float>& whole)
    {
        for (const auto& [y, z] : part)
        {
            CAPTURE(y);
            const auto other = whole.find(y);
            REQUIRE(other != whole.end());
            CHECK(z == doctest::Approx(other->second).epsilon(1e-4));
        }
    }
} // namespace

TEST_CASE("hlod build: a streamed terrain's coarser HLODs meet each other and the level below along their edges")
{
    // Four tiles a side, so two level-1 HLODs of 2 x 2 tiles stand side by side along x = 20.
    const tiled_ground ground = make_tiled_ground(4);
    const auto tile = [&ground](std::size_t x, std::size_t y) { return ground_hlod(ground, ground.tiles[y * 4 + x]); };
    std::size_t merged = 0;
    const auto square = [&tile, &merged](std::size_t x, std::size_t y)
    {
        const std::array<assets::cell_hlod, 4> cells{tile(x, y), tile(x + 1, y), tile(x, y + 1), tile(x + 1, y + 1)};
        merged = 0;
        for (const assets::cell_hlod& cell : cells)
        {
            merged += cell.mesh.indices.size() / 3;
        }
        return parent_hlod({&cells[0], &cells[1], &cells[2], &cells[3]});
    };
    const assets::cell_hlod west = square(0, 0);
    CHECK(west.mesh.indices.size() / 3 < merged / 2);
    const assets::cell_hlod east = square(2, 0);

    // Along x = 20 both keep every vertex the tiles' grids give it, at the same heights.
    const std::size_t quads = assets::hlod_options{}.terrain_quads;
    const std::map<int, float> west_edge = heights_along(west.mesh, 20.0f);
    const std::map<int, float> east_edge = heights_along(east.mesh, 20.0f);
    CHECK(west_edge.size() == 2 * quads + 1);
    CHECK(east_edge.size() == 2 * quads + 1);
    check_edge_within(west_edge, east_edge);
    check_edge_within(east_edge, west_edge);

    // The HLOD of a tile east of it, drawn beside it where the cells are nearer.
    const std::map<int, float> tile_edge = heights_along(tile(2, 0).mesh, 20.0f);
    CHECK(tile_edge.size() == quads + 1);
    check_edge_within(tile_edge, west_edge);

    // A level further up, over the two western squares.
    const assets::cell_hlod north_west = square(0, 2);
    const std::map<int, float> above_edge = heights_along(parent_hlod({&west, &north_west}).mesh, 20.0f);
    CHECK(above_edge.size() == 4 * quads + 1);
    check_edge_within(east_edge, above_edge);

    // Inside, the tiles' surfaces are one: an edge that one triangle alone has lies on the square's border.
    const std::vector<core::math::vec3> positions = positions_of(west.mesh);
    using place = std::array<long, 3>;
    const auto place_of = [&](std::size_t corner)
    {
        const core::math::vec3& at = positions[west.mesh.indices[corner]];
        return place{std::lround(at.x * 1000.0f), std::lround(at.y * 1000.0f), std::lround(at.z * 1000.0f)};
    };
    std::set<std::pair<place, place>> edges;
    for (std::size_t corner = 0; corner < west.mesh.indices.size(); ++corner)
    {
        edges.emplace(place_of(corner), place_of(corner % 3 == 2 ? corner - 2 : corner + 1));
    }
    std::size_t inside = 0;
    for (const auto& [from, to] : edges)
    {
        const bool border = (from[0] == to[0] && (from[0] == 0 || from[0] == 20000)) ||
                            (from[1] == to[1] && (from[1] == 0 || from[1] == 20000));
        inside += !border && !edges.contains({to, from}) ? 1 : 0;
    }
    CHECK(inside == 0);
}

TEST_CASE("hlod build: a streamed terrain's tile beside other meshes keeps its edge in a coarser HLOD within the cap")
{
    // The -X, -Y tile under 300 small boxes and the +X, -Y one, merged a level up into fewer triangles than either
    // has: the boxes, which the regular simplifier cannot join, give way to the sloppy one.
    const tiled_ground ground = make_tiled_ground(2);
    const assets::cell_hlod built_up = ground_hlod(ground, ground.tiles[0] + small_boxes());
    const assets::cell_hlod bare = ground_hlod(ground, ground.tiles[1]);
    const std::size_t cap = 1500;
    const assets::cell_hlod parent = parent_hlod(
        {&built_up, &bare}, assets::hlod_options{.reduction = 1.0f, .max_error = 1.0f, .max_triangles = cap});
    CHECK((built_up.mesh.indices.size() + bare.mesh.indices.size()) / 3 > 2 * cap);
    CHECK(parent.mesh.indices.size() / 3 <= cap);

    // Along y = 10, where the terrain's other two tiles meet it, each tile's half of the edge is whole.
    std::set<int> edge;
    for (const core::math::vec3& position : positions_of(parent.mesh))
    {
        if (std::abs(position.y - 10.0f) < 1e-3f)
        {
            edge.insert(static_cast<int>(std::lround(position.x * 100.0f)));
        }
    }
    CHECK(edge.size() == 2 * assets::hlod_options{}.terrain_quads + 1u);
}

TEST_CASE("hlod cook: a streamed terrain's coarser HLODs meet each other and the cells' along their edges")
{
    // A hilly 20 m terrain centred on the origin over cells of 10 m, so each of its four tiles is in a square of 2 x 2
    // cells of its own.
    tests::temporary_directory source;
    const std::vector<std::byte> bytes = assets::encode_heightmap(make_tiled_ground(2).heights, "terrain/ground.r16");
    source.write_file("content/terrain/ground.r16",
                      std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    source.write_file("content/world/objects.scene.json",
                      R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    source.write_file("content/world/objects.objects/0123456789abcdef0123456789abcdef.object.json",
                      R"({"format": "alphaengine.scene.object", "version": 4,
        "guid": "0123456789abcdef0123456789abcdef", "order": 1, "nodes": [{"id": 1, "name": "ground",
        "parent": null, "active": true,
        "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "world_object", "fields": {}},
                       {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                      "height_scale": 6}}]}]})");
    assets::world_layout layout;
    layout.objects = "world/objects.scene.json";
    layout.streaming.hlod_distance = 100.0f;
    layout.streaming.hlod_levels = {400.0f};
    layout.grids = {{.name = "main", .cell_size = 10.0f}};
    source.write_file("content/world/ground.world.json", assets::to_json(layout));
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    CHECK(cook_world_through(source, scratch.path() / "first", cache).hlods == 8);
    // Taken from the cache, the same files.
    CHECK(cook_world_through(source, scratch.path() / "second", cache).hlods_reused == 8);
    CHECK(files_under(scratch.path() / "first") == files_under(scratch.path() / "second"));

    const std::filesystem::path content = scratch.path() / "first/content";
    std::string error;
    const std::optional<assets::world_layout> cooked =
        assets::parse_world_layout(tests::read_file(content / "world/ground.world.json"), &error);
    REQUIRE_MESSAGE(cooked.has_value(), error);
    // The heights along x = 0 of the HLOD drawn by the scene @p hlod, named for the GUID its cooked model has.
    const auto edge_of = [&content](const std::string& hlod)
    {
        const std::string guid = std::filesystem::path{hlod}.stem().stem().string();
        const assets::gltf_document model =
            assets::read_cooked_model(tests::read_file(content / "cooked" / (guid + ".amodel")),
                                      "hlod.glb",
                                      [](const std::string&) { return std::optional<assets::image>{}; });
        REQUIRE(model.primitives.size() == 1u);
        return heights_along(model.primitives.front().geometry, 0.0f);
    };
    // The southern ones on either side of x = 0.
    std::map<int, float> west;
    std::map<int, float> east;
    std::map<int, float> east_cell;
    REQUIRE(cooked->hlod_nodes.size() == 4u);
    for (const assets::world_hlod_node& node : cooked->hlod_nodes)
    {
        if (node.max.y < 5.0)
        {
            (node.max.x < 5.0 ? west : east) = edge_of(node.hlod);
        }
    }
    REQUIRE(cooked->cells.size() == 4u);
    for (const assets::world_cell& cell : cooked->cells)
    {
        if (cell.max.y < 5.0 && cell.max.x > 5.0)
        {
            east_cell = edge_of(cell.hlod);
        }
    }
    CHECK(west.size() == assets::hlod_options{}.terrain_quads + 1u);
    CHECK(east.size() == west.size());
    CHECK(east_cell.size() == west.size());
    check_edge_within(west, east);
    check_edge_within(west, east_cell);
}

TEST_CASE("hlod cook: a streamed terrain's tiles are built again when the heightmap they were cut from changes")
{
    tests::temporary_directory source;
    // A 20 m terrain centred on (10, 10) on a world of 10 m cells, edited as one object: four tiles.
    const auto write_heights = [&source](uint16_t height)
    {
        assets::heightmap heights;
        heights.resolution = 9;
        heights.samples.assign(81, height);
        const std::vector<std::byte> bytes = assets::encode_heightmap(heights, "terrain/ground.r16");
        source.write_file("content/terrain/ground.r16",
                          std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    };
    write_heights(10000);
    source.write_file("content/world/objects.scene.json",
                      R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})");
    source.write_file("content/world/objects.objects/0123456789abcdef0123456789abcdef.object.json",
                      R"({"format": "alphaengine.scene.object", "version": 4,
        "guid": "0123456789abcdef0123456789abcdef", "order": 1, "nodes": [{"id": 1, "name": "ground",
        "parent": null, "active": true,
        "transform": {"position": [10, 10, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "world_object", "fields": {}},
                       {"type": "terrain", "fields": {"heightmap": "terrain/ground.r16", "size": 20,
                                                      "height_scale": 8}}]}]})");
    assets::world_layout layout;
    layout.objects = "world/objects.scene.json";
    layout.streaming.hlod_distance = 100.0f;
    layout.grids = {{.name = "main", .cell_size = 10.0f}};
    source.write_file("content/world/ground.world.json", assets::to_json(layout));
    source.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "World"})");
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};

    const assets::cook_report first = cook_world_through(source, scratch.path() / "first", cache);
    CHECK(first.hlods == 4);
    CHECK(first.hlods_reused == 0);
    CHECK(cook_world_through(source, scratch.path() / "second", cache).hlods_reused == 4);

    // The tiles' scenes name the same paths, but what is cut from the changed heightmap differs:
    // the tiles' HLODs, cooked models, are built again from it.
    write_heights(40000);
    const assets::cook_report raised = cook_world_through(source, scratch.path() / "raised", cache);
    CHECK(raised.hlods == 4);
    CHECK(raised.hlods_reused == 0);
    const std::map<std::string, std::string> before = files_under(scratch.path() / "first");
    const std::map<std::string, std::string> after = files_under(scratch.path() / "raised");
    std::size_t rebuilt = 0;
    for (const auto& [path, bytes] : before)
    {
        if (path.find("cooked/") != std::string::npos && after.contains(path) && after.at(path) != bytes)
        {
            ++rebuilt;
        }
    }
    CHECK(rebuilt > 0);
}

namespace
{
    // write_two_cell_world, with a fourth cell holding the sample crate model, its geometry from models/crate.bin.
    void write_world_with_model(const tests::temporary_directory& source)
    {
        write_two_cell_world(source);
        const std::filesystem::path samples =
            std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "sample_content";
        for (const char* file : {"models/crate.gltf", "models/crate.bin", "textures/crate.png"})
        {
            std::filesystem::create_directories((source.path() / "content" / file).parent_path());
            std::filesystem::copy_file(samples / file, source.path() / "content" / file);
        }
        source.write_file("content/world/d.scene.json",
                          scene(R"({"id": 1, "name": "crate", "parent": null, "active": true,
                "transform": {"position": [32, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
                "components": [{"type": "mesh", "fields": {"mesh": "gltf:models/crate.gltf#mesh0/prim0",
                "material": {"type": "standard", "fields": {"base_color": [1, 1, 1, 1]}}}}]})"));
        source.write_file("content/world/row.world.json", R"({"format": "alphaengine.world", "version": 1,
            "streaming": {"hlod_distance": 100}, "cells": [
            {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, -2, -2], "max": [10, 2, 2]}},
            {"name": "b", "scene": "world/b.scene.json", "bounds": {"min": [10, -2, -2], "max": [20, 2, 2]}},
            {"name": "c", "scene": "world/c.scene.json", "bounds": {"min": [20, -2, -2], "max": [30, 2, 2]}},
            {"name": "d", "scene": "world/d.scene.json", "bounds": {"min": [30, -2, -2], "max": [40, 2, 2]}}]})");
    }
} // namespace

TEST_CASE("hlod cook: a cell whose model's geometry changed is built again, and the others are not")
{
    tests::temporary_directory source;
    write_world_with_model(source);
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    const assets::cook_report first = cook_world_through(source, scratch.path() / "first", cache);
    CHECK(first.hlods == 3);
    CHECK(first.hlods_reused == 0);
    CHECK(cook_world_through(source, scratch.path() / "again", cache).hlods_reused == 3);

    // The crate shrinks: its buffer, a file the glTF names, changes and the glTF file does not.
    const std::filesystem::path buffer = source.path() / "content/models/crate.bin";
    std::string bytes = tests::read_file(buffer);
    REQUIRE(bytes.size() >= 24 * 3 * sizeof(float));
    for (std::size_t i = 0; i < 24 * 3; ++i)
    {
        float value = 0.0f;
        std::memcpy(&value, bytes.data() + i * sizeof(float), sizeof(float));
        value *= 0.5f;
        std::memcpy(bytes.data() + i * sizeof(float), &value, sizeof(float));
    }
    source.write_file("content/models/crate.bin", bytes);
    const assets::cook_report shrunk = cook_world_through(source, scratch.path() / "shrunk", cache);
    CHECK(shrunk.hlods == 3);
    CHECK(shrunk.hlods_reused == 2);
    // Cell d's HLOD model, which the crate's own cooked model changing would not show: it is cooked in both runs.
    const auto hlod_model_of_d = [&](const std::string& run)
    {
        const nlohmann::json world =
            nlohmann::json::parse(tests::read_file(scratch.path() / run / "content/world/row.world.json"));
        for (const nlohmann::json& cell : world["cells"])
        {
            if (cell["name"] == "d")
            {
                const std::string scene = cell["hlod"].get<std::string>();
                const std::string guid = std::filesystem::path{scene}.stem().stem().string();
                return tests::read_file(scratch.path() / run / "content/cooked" / (guid + ".amodel"));
            }
        }
        FAIL("the cooked world has no cell d");
        return std::string{};
    };
    const std::string before = hlod_model_of_d("first");
    CHECK_FALSE(before.empty());
    CHECK(hlod_model_of_d("shrunk") != before);
}

TEST_CASE("hlod cook: a cell whose texture was removed is built again, and the others are not")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    cook_world_through(source, scratch.path() / "first", cache);

    // The second cell's texture goes: its HLOD bakes the material's factors alone from now on.
    std::filesystem::remove(source.path() / "content/blue.png");
    const assets::cook_report removed = cook_world_through(source, scratch.path() / "removed", cache);
    CHECK(removed.hlods == 2);
    CHECK(removed.hlods_reused == 1);
    CHECK(cook_world_through(source, scratch.path() / "still_removed", cache).hlods_reused == 2);
}

TEST_CASE("hlod build: a level-1 HLOD covers its children, its texels baked from theirs")
{
    // Two cells' textured HLODs, a red box and a blue one 6 m apart, merged into the HLOD a level up.
    const assets::image red{4, 4, assets::color{255, 0, 0, 255}};
    const assets::image blue{4, 4, assets::color{0, 0, 255, 255}};
    const auto cell = [&](float x, const char* map)
    {
        return assets::build_textured_cell_hlod(
            scene(textured_box(1, x, map)),
            assets::hlod_loaders{.mesh = generate,
                                 .texture = [&](const std::string& path, const std::string&) -> const assets::image*
                                 { return path == "red.png" ? &red : &blue; }},
            assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f},
            {.size = 32, .padding = 2});
    };
    const std::optional<assets::cell_hlod> left = cell(-3.0f, "red.png");
    const std::optional<assets::cell_hlod> right = cell(3.0f, "blue.png");
    REQUIRE(left.has_value());
    REQUIRE(right.has_value());
    REQUIRE(left->textures.has_value());

    const std::optional<assets::cell_hlod> parent = assets::build_parent_hlod(
        {&*left, &*right}, assets::hlod_options{.reduction = 1.0f, .max_error = 0.0f}, {.size = 64, .padding = 2});
    REQUIRE(parent.has_value());
    REQUIRE(parent->textures.has_value());
    CHECK(parent->source_triangles == left->source_triangles + right->source_triangles);
    // It covers both children's boxes.
    REQUIRE(parent->mesh.bounds.has_value());
    CHECK(parent->mesh.bounds->min.x == doctest::Approx(left->mesh.bounds->min.x));
    CHECK(parent->mesh.bounds->max.x == doctest::Approx(right->mesh.bounds->max.x));
    // Each of its triangles bakes the colour of the child it came from.
    std::vector<assets::vertex_position_uv_normal_tangent> records(parent->mesh.vertex_bytes.size() /
                                                                   sizeof(assets::vertex_position_uv_normal_tangent));
    std::memcpy(records.data(), parent->mesh.vertex_bytes.data(), parent->mesh.vertex_bytes.size());
    for (std::size_t t = 0; t + 2 < parent->mesh.indices.size(); t += 3)
    {
        const auto& a = records[parent->mesh.indices[t]];
        const auto& b = records[parent->mesh.indices[t + 1]];
        const auto& c = records[parent->mesh.indices[t + 2]];
        const float x = (a.pos.x + b.pos.x + c.pos.x) / 3.0f;
        const assets::color baked = texel_at(parent->textures->base_color, (a.uv + b.uv + c.uv) / 3.0f);
        CAPTURE(x);
        CHECK((x < 0.0f ? baked.r : baked.b) >= 250);
        CHECK((x < 0.0f ? baked.b : baked.r) <= 5);
    }
    CHECK_FALSE(assets::build_parent_hlod({}).has_value());
}

namespace
{
    // A shared store that holds nothing and runs @p on_first_miss the first time the cook asks it for an entry: on
    // the first local miss, between the cook taking a file's digest and building from it.
    class miss_hook final : public assets::derived_data_remote
    {
    public:
        explicit miss_hook(std::function<void()> on_first_miss) : m_on_first_miss{std::move(on_first_miss)} {}

        std::optional<std::vector<std::byte>> get(std::string_view /*key*/) override
        {
            if (m_on_first_miss)
            {
                std::exchange(m_on_first_miss, {})();
            }
            return std::nullopt;
        }

        bool put(std::string_view /*key*/, std::span<const std::byte> /*entry*/) override
        {
            return true;
        }

        std::string describe() const override
        {
            return "miss hook";
        }

    private:
        std::function<void()> m_on_first_miss;
    };

    // A prefab of one box in @p rgb, for the world's first cell.
    std::string coloured_prefab(const char* rgb)
    {
        std::string text = prefab_text();
        text.replace(text.find("[1, 0, 0, 1]"), std::string_view{"[1, 0, 0, 1]"}.size(), rgb);
        return text;
    }
} // namespace

TEST_CASE("hlod cook: a node over a cell whose prefab changed while the world cooked is not kept for later cooks")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    source.write_file("content/prefabs/crate.prefab.json", coloured_prefab("[1, 0, 0, 1]"));
    source.write_file("content/world/a.scene.json", scene(R"({"id": 1, "name": "crate", "parent": null,
        "active": true, "transform": {"position": [2, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "prefab": "prefabs/crate.prefab.json"})"));
    source.write_file("content/world/row.world.json", R"({"format": "alphaengine.world", "version": 2,
        "streaming": {"hlod_distance": 100, "hlod_levels": [400]},
        "grids": [{"name": "main", "cell_size": 10}], "cells": [
        {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, -2, -2], "max": [10, 2, 2]}},
        {"name": "b", "scene": "world/b.scene.json", "bounds": {"min": [10, -2, -2], "max": [20, 2, 2]}}]})");
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    CHECK(cook_world_through(source, scratch.path() / "first", cache).hlods == 3);

    // The red prefab turns blue, then green as the cook builds the first cell: that cell's HLOD is built
    // from a file other than the one it was keyed on, so neither it nor the node over it is kept.
    source.write_file("content/prefabs/crate.prefab.json", coloured_prefab("[0, 0, 1, 1]"));
    miss_hook hook{[&source]
                   { source.write_file("content/prefabs/crate.prefab.json", coloured_prefab("[0, 1, 0, 1]")); }};
    cache.set_remote(&hook);
    const assets::cook_report changing = cook_world_through(source, scratch.path() / "changing", cache);
    cache.set_remote(nullptr);
    CHECK(changing.hlods == 3);
    CHECK(changing.hlods_reused == 1);

    // Green and settled: the cell is built again, to the bytes the last cook wrote, and so is the node over it,
    // which the cache does not hold under those children's files.
    const assets::cook_report settled = cook_world_through(source, scratch.path() / "settled", cache);
    CHECK(settled.hlods == 3);
    CHECK(settled.hlods_reused == 1);
    CHECK(cook_world_through(source, scratch.path() / "again", cache).hlods_reused == 3);
}

TEST_CASE("hlod cook: a node built without a child that does not read back is not kept for later cooks")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    const auto write_world = [&source](const char* levels)
    {
        source.write_file("content/world/row.world.json",
                          std::string{R"({"format": "alphaengine.world", "version": 2,
            "streaming": {"hlod_distance": 100, "hlod_levels": [)"} +
                              levels + R"(]},
            "grids": [{"name": "main", "cell_size": 10}], "cells": [
            {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, -2, -2], "max": [10, 2, 2]}},
            {"name": "b", "scene": "world/b.scene.json", "bounds": {"min": [10, -2, -2], "max": [20, 2, 2]}}]})");
    };
    // The cells' HLODs alone first, so the cook with a level over them takes both from the cache.
    write_world("");
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};
    CHECK(cook_world_through(source, scratch.path() / "cells", cache).hlods == 2);
    // Cell a's HLOD model, by the GUID its HLOD scene is named for, the same in every cook.
    const nlohmann::json cooked_world =
        nlohmann::json::parse(tests::read_file(scratch.path() / "cells/content/world/row.world.json"));
    std::string guid;
    for (const nlohmann::json& cell : cooked_world["cells"])
    {
        if (cell["name"] == "a")
        {
            guid = std::filesystem::path{cell["hlod"].get<std::string>()}.stem().stem().string();
        }
    }
    REQUIRE_FALSE(guid.empty());

    // With the level: the node's lookup is the cook's first miss, and the hook takes cell a's model away just
    // before the node reads its children back, so the node is built over cell b alone and not kept.
    write_world("400");
    const std::filesystem::path model = scratch.path() / "level/content/cooked" / (guid + ".amodel");
    bool removed = false;
    miss_hook hook{[&] { removed = std::filesystem::remove(model); }};
    cache.set_remote(&hook);
    const assets::cook_report level = cook_world_through(source, scratch.path() / "level", cache);
    cache.set_remote(nullptr);
    CHECK(removed);
    CHECK(level.hlods == 3);
    CHECK(level.hlods_reused == 2);

    // The next cook builds the node again over both cells, and keeps it; the one after takes all three.
    const assets::cook_report rebuilt = cook_world_through(source, scratch.path() / "rebuilt", cache);
    CHECK(rebuilt.hlods == 3);
    CHECK(rebuilt.hlods_reused == 2);
    CHECK(cook_world_through(source, scratch.path() / "again", cache).hlods_reused == 3);
}

TEST_CASE("hlod cook: a coarser level's node is taken from the cache while the HLODs it covers are unchanged")
{
    tests::temporary_directory source;
    write_two_cell_world(source);
    // The same two cells on a grid of 10 m cells, with a level over them.
    source.write_file("content/world/row.world.json", R"({"format": "alphaengine.world", "version": 2,
        "streaming": {"hlod_distance": 100, "hlod_levels": [400]},
        "grids": [{"name": "main", "cell_size": 10}], "cells": [
        {"name": "a", "scene": "world/a.scene.json", "bounds": {"min": [0, -2, -2], "max": [10, 2, 2]}},
        {"name": "b", "scene": "world/b.scene.json", "bounds": {"min": [10, -2, -2], "max": [20, 2, 2]}}]})");
    tests::temporary_directory scratch;
    assets::derived_data_cache cache{scratch.path() / "ddc"};

    // The two cells' HLODs and the node over them, built afresh, then all three taken.
    const assets::cook_report first = cook_world_through(source, scratch.path() / "first", cache);
    CHECK(first.hlods == 3);
    CHECK(first.hlods_reused == 0);
    const assets::cook_report second = cook_world_through(source, scratch.path() / "second", cache);
    CHECK(second.hlods == 3);
    CHECK(second.hlods_reused == 3);
    CHECK(files_under(scratch.path() / "first") == files_under(scratch.path() / "second"));

    // A cell under it changes: that cell and the node are built again, the other cell taken.
    source.write_file("content/world/b.scene.json", scene(textured_box(1, 14.0f, "blue.png")));
    const assets::cook_report moved = cook_world_through(source, scratch.path() / "moved", cache);
    CHECK(moved.hlods == 3);
    CHECK(moved.hlods_reused == 1);
    // Without the cache, the same bytes: a node over cells the cache gave is the node built afresh.
    tests::temporary_directory fresh;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(assets::cook_project(source.path(), fresh.path(), &report));
    }
    CHECK(files_under(scratch.path() / "moved") == files_under(fresh.path()));
}
