// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/math/math.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A 3 x 3 heightmap rising from 0 on the -X edge to the top on the +X
    // edge.
    assets::heightmap slope()
    {
        assets::heightmap heights;
        heights.resolution = 3;
        heights.samples = {0, 32768, 65535, 0, 32768, 65535, 0, 32768, 65535};
        return heights;
    }

    // A 2 x 2 splat map whose -X, +Y texel is a hole.
    assets::image holed_splat()
    {
        assets::image splat{2, 2, assets::color{255, 0, 0, 0}};
        splat.set_pixel(0, 0, assets::color{0, 0, 0, 0});
        return splat;
    }

    std::string raw_file(const assets::heightmap& heights)
    {
        const std::vector<std::byte> bytes = assets::encode_heightmap(heights, "slope.r16");
        return std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    constexpr std::string_view k_terrain_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "ground",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "terrain", "fields": {"heightmap": "terrain/slope.r16", "size": 100, "height_scale": 10,
                                               "layer1_color": [0.5, 0.25, 1, 1],
                                               "layer_scale": [4, 8, 16, 32],
                                               "layer_roughness": [0.5, 0.6, 0.7, 0.8],
                                               "lod_distance": 3, "casts_shadow": false}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("terrain component: the queries read the surface where its node places it, and nothing in a hole")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"ground"});
    owner.transform.set_position(core::math::vec3{1000.0f, 0.0f, 50.0f});
    scene.propagate_transforms();
    runtime::terrain_component terrain;
    terrain.size = 100.0f;
    terrain.height_scale = 10.0f;
    terrain.set_heightmap(slope());
    runtime::terrain_component* attached = owner.add_component(std::move(terrain));
    REQUIRE(attached != nullptr);

    // The -X edge at the node's height, the +X edge 10 m above it, halfway between at the middle.
    REQUIRE(attached->height_at(owner, 950.0f, 0.0f).has_value());
    CHECK(*attached->height_at(owner, 950.0f, 0.0f) == doctest::Approx(50.0f));
    CHECK(*attached->height_at(owner, 1050.0f, 20.0f) == doctest::Approx(60.0f));
    CHECK(*attached->height_at(owner, 1000.0f, -30.0f) == doctest::Approx(55.0f).epsilon(0.001));
    CHECK_FALSE(attached->height_at(owner, 900.0f, 0.0f).has_value());
    const core::math::vec3 normal = attached->normal_at(owner, 1000.0f, 0.0f);
    CHECK(normal.x < 0.0f);
    CHECK(normal.z > 0.9f);

    // The splat map's -X, +Y texel is a hole.
    CHECK_FALSE(attached->has_holes());
    attached->set_splat_map(holed_splat());
    CHECK(attached->has_holes());
    CHECK(attached->is_hole(-25.0f, 25.0f));
    CHECK_FALSE(attached->is_hole(25.0f, 25.0f));
    CHECK_FALSE(attached->height_at(owner, 975.0f, 25.0f).has_value());
    CHECK(attached->height_at(owner, 1025.0f, 25.0f).has_value());

    // Turned a quarter about Z, the slope rises along the world's +Y.
    owner.transform.set_quaternion(core::math::quat_from_basis(
        core::math::vec3{0.0f, 1.0f, 0.0f}, core::math::vec3{-1.0f, 0.0f, 0.0f}, core::math::vec3{0.0f, 0.0f, 1.0f}));
    scene.propagate_transforms();
    CHECK(*attached->height_at(owner, 1000.0f, 50.0f) == doctest::Approx(60.0f).epsilon(0.001));
    CHECK(*attached->height_at(owner, 1000.0f, -50.0f) == doctest::Approx(50.0f).epsilon(0.001));

    // A clone carries the maps and settings, and builds its own tiles.
    const runtime::terrain_component copy = attached->clone();
    CHECK(copy.size == doctest::Approx(100.0f));
    CHECK(copy.heightmap().samples == slope().samples);
    CHECK(copy.has_holes());
    CHECK(copy.tile_count() == 0);
    scenes.quit();
}

TEST_CASE("terrain component: a scene file reads its heightmap and saves its settings")
{
    tests::mounted_content content;
    content.write("terrain/slope.r16", raw_file(slope()));
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_terrain_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* ground = scene.find(core::string_id{"ground"});
    REQUIRE(ground != nullptr);
    const runtime::terrain_component* terrain = ground->get_component<runtime::terrain_component>();
    REQUIRE(terrain != nullptr);
    CHECK(terrain->heightmap().resolution == 3);
    CHECK(terrain->heightmap_reference() == "terrain/slope.r16");
    CHECK(terrain->size == doctest::Approx(100.0f));
    CHECK(terrain->height_scale == doctest::Approx(10.0f));
    CHECK(terrain->layers().colors[1].y == doctest::Approx(0.25f));
    CHECK(terrain->layers().scale.w == doctest::Approx(32.0f));
    CHECK(terrain->layers().roughness.x == doctest::Approx(0.5f));
    CHECK(terrain->lod_distance == doctest::Approx(3.0f));
    CHECK_FALSE(terrain->casts_shadow);
    CHECK(*terrain->height_at(*ground, 50.0f, 0.0f) == doctest::Approx(10.0f));

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "terrain");
    const nlohmann::json& fields = component["fields"];
    CHECK(fields["heightmap"] == "terrain/slope.r16");
    CHECK(fields["splat_map"] == "");
    CHECK(fields["size"].get<double>() == doctest::Approx(100.0));
    CHECK(fields["layer1_color"][2].get<double>() == doctest::Approx(1.0));
    CHECK(fields["layer_scale"][1].get<double>() == doctest::Approx(8.0));
    CHECK(fields["casts_shadow"] == false);
    scenes.quit();
}

TEST_CASE("terrain component: brushes edit its maps, note the samples they reach and save the maps to their files")
{
    tests::mounted_content content;
    content.write("terrain/slope.r16", raw_file(slope()));
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& owner = scene.create_node(core::string_id{"ground"});
    owner.transform.set_position(core::math::vec3{0.0f, 0.0f, 5.0f});
    scene.propagate_transforms();
    runtime::terrain_component made;
    made.size = 100.0f;
    made.height_scale = 10.0f;
    REQUIRE(made.set_heightmap("terrain/slope.r16", nullptr));
    runtime::terrain_component* terrain = owner.add_component(std::move(made));
    REQUIRE(terrain != nullptr);
    CHECK_FALSE(terrain->modified());
    const uint64_t maps = terrain->maps_revision();
    const uint64_t start = terrain->edit_revision();
    REQUIRE(terrain->edited_since(start).has_value());
    CHECK(terrain->edited_since(start)->empty());

    // Lowering the middle sample (50 m from either edge, 5 m up) by 2 m.
    assets::terrain_brush lower{};
    lower.mode = assets::terrain_brush_mode::lower;
    lower.radius = 10.0f;
    lower.falloff = 0.0f;
    lower.strength = 2.0f;
    const assets::terrain_edit sculpted = terrain->apply_brush(owner, core::math::vec3{0.0f, 0.0f, 0.0f}, lower);
    CHECK(sculpted.samples == assets::terrain_rect{1, 1, 2, 2});
    CHECK(terrain->modified());
    CHECK(terrain->maps_revision() == maps);
    CHECK(terrain->edit_revision() != start);
    CHECK(*terrain->height_at(owner, 0.0f, 0.0f) == doctest::Approx(8.0f).epsilon(0.001));
    REQUIRE(terrain->edited_since(start).has_value());
    CHECK(*terrain->edited_since(start) == sculpted.samples);
    CHECK(terrain->edited_since(terrain->edit_revision())->empty());

    // Saving writes the edited heightmap back to its file, which reads as the terrain holds it.
    std::string error;
    REQUIRE(terrain->save(nullptr, &error));
    CHECK_FALSE(terrain->modified());
    std::vector<std::byte> bytes;
    REQUIRE(core::default_vfs().read_file("terrain/slope.r16", bytes));
    std::string decode_error;
    const std::optional<assets::heightmap> saved = assets::decode_heightmap(bytes, "slope.r16", decode_error);
    REQUIRE(saved.has_value());
    CHECK(saved->samples == terrain->heightmap().samples);
    CHECK(saved->at(1, 1) < 32768);

    // Writing the sample back, as an undo does, raises the surface again and notes the edit.
    const uint64_t saved_revision = terrain->edit_revision();
    const std::vector<uint16_t> original{32768};
    REQUIRE(terrain->write_maps(assets::terrain_rect{1, 1, 2, 2}, original, {}, {}));
    CHECK(terrain->modified());
    CHECK(*terrain->height_at(owner, 0.0f, 0.0f) == doctest::Approx(10.0f).epsilon(0.001));
    CHECK(*terrain->edited_since(saved_revision) == assets::terrain_rect{1, 1, 2, 2});
    // A rectangle past the map, or one given too few values, writes nothing.
    CHECK_FALSE(terrain->write_maps(assets::terrain_rect{2, 2, 4, 4}, std::vector<uint16_t>(4, 0), {}, {}));
    CHECK_FALSE(terrain->write_maps(assets::terrain_rect{0, 0, 2, 2}, original, {}, {}));
    CHECK(terrain->heightmap().at(0, 0) == 0);

    // Painting a terrain with no splat map makes one, which has no file to be saved to.
    assets::terrain_brush paint{};
    paint.mode = assets::terrain_brush_mode::paint;
    paint.radius = 30.0f;
    paint.strength = 1.0f;
    paint.layer = 3;
    const assets::terrain_edit painted = terrain->apply_brush(owner, core::math::vec3{-25.0f, 25.0f, 0.0f}, paint);
    CHECK(painted.texels == assets::terrain_rect{0, 0, 1, 1});
    REQUIRE(terrain->splat_map().get_width() == 2);
    CHECK(terrain->splat_map().get_pixel(0, 0).a == 255);
    CHECK(terrain->splat_map().get_pixel(1, 1).a == 64);
    CHECK_FALSE(terrain->save(nullptr, &error));
    CHECK(error.find("splat map") != std::string::npos);

    // A hole brush cuts the painted texel; setting a map forgets the edits.
    assets::terrain_brush hole{};
    hole.mode = assets::terrain_brush_mode::hole;
    hole.radius = 10.0f;
    const uint64_t before_hole = terrain->edit_revision();
    terrain->apply_brush(owner, core::math::vec3{-25.0f, 25.0f, 0.0f}, hole);
    CHECK(terrain->has_holes());
    CHECK_FALSE(terrain->height_at(owner, -25.0f, 25.0f).has_value());
    REQUIRE(terrain->edited_since(before_hole).has_value());
    CHECK_FALSE(terrain->edited_since(before_hole)->empty());
    // Writing the texel back fills the hole.
    const std::vector<assets::color> layer{assets::color{255, 0, 0, 0}};
    REQUIRE(terrain->write_maps({}, {}, assets::terrain_rect{0, 0, 1, 1}, layer));
    CHECK_FALSE(terrain->has_holes());
    CHECK(terrain->height_at(owner, -25.0f, 25.0f).has_value());
    terrain->set_splat_map(assets::image{});
    CHECK(terrain->maps_revision() != maps);
    CHECK_FALSE(terrain->edited_since(before_hole).has_value());
    CHECK_FALSE(terrain->has_holes());
    scenes.quit();
}

TEST_CASE("terrain component: a tile reads its heightmap's ring as the samples beyond its edges, and saves the fields")
{
    tests::temporary_directory directory;
    // The slope's samples inside a ring of one more step down the slope on each side.
    assets::heightmap padded;
    padded.resolution = 5;
    padded.samples = {1,     2,  3,  4, 5,     10,    0,  32768, 65535, 11, 20, 0, 32768,
                      65535, 21, 30, 0, 32768, 65535, 31, 6,     7,     8,  9,  99};
    directory.write_file("terrain/tile.heightmap.r16", raw_file(padded));
    const std::string scene_text = R"({"format": "alphaengine.scene", "version": 4, "nodes": [{"id": 1, "name": "tile",
        "parent": null, "active": true, "transform": {"position": [0, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
        "components": [{"type": "terrain", "fields": {"apron": true, "heightmap": ")" +
                                   (directory.path() / "terrain/tile.heightmap.r16").generic_string() +
                                   R"(", "size": 100, "height_scale": 10, "joined_edges": 3, "source_size": 300,
                                   "source_offset": [0.5, 0.25]}}]}]})";
    directory.write_file("tile.scene.json", scene_text);

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene* loaded = runtime::load_scene(scenes, (directory.path() / "tile.scene.json").generic_string());
    REQUIRE(loaded != nullptr);
    runtime::node* tile = loaded->find(core::string_id{"tile"});
    REQUIRE(tile != nullptr);
    const runtime::terrain_component* terrain = tile->get_component<runtime::terrain_component>();
    REQUIRE(terrain != nullptr);
    CHECK(terrain->apron());
    REQUIRE(terrain->heightmap().resolution == 3u);
    CHECK(terrain->heightmap().samples == slope().samples);
    CHECK(terrain->heightmap().has_apron());
    CHECK(terrain->heightmap().at_beyond(-1, 0) == 10);
    CHECK(terrain->heightmap().at_beyond(3, 2) == 31);
    CHECK(terrain->joined_edges == 3u);
    CHECK(terrain->source_size == doctest::Approx(300.0f));
    CHECK(terrain->source_offset.x == doctest::Approx(0.5f));
    CHECK(terrain->heightfield().joined_edges == 3u);

    // Turning the apron off puts the ring back around the samples, as the file has it but for its corners.
    runtime::terrain_component copy = terrain->clone();
    copy.set_apron(false);
    REQUIRE(copy.heightmap().resolution == 5u);
    CHECK(copy.heightmap().at(1, 1) == 0);
    CHECK(copy.heightmap().at(0, 1) == 10);
    CHECK(copy.heightmap().at(2, 0) == 3);

    // An edited tile saves its heightmap in the form it read it: its ring kept around its samples.
    runtime::terrain_component* edited = tile->get_component<runtime::terrain_component>();
    assets::terrain_brush lower{};
    lower.mode = assets::terrain_brush_mode::lower;
    lower.radius = 10.0f;
    lower.falloff = 0.0f;
    lower.strength = 2.0f;
    edited->apply_brush(*tile, core::math::vec3{0.0f, 0.0f, 0.0f}, lower);
    std::string error;
    REQUIRE_MESSAGE(edited->save(nullptr, &error), error);
    std::string reason;
    const std::string written = tests::read_file(directory.path() / "terrain/tile.heightmap.r16");
    const std::vector<std::byte> bytes(reinterpret_cast<const std::byte*>(written.data()),
                                       reinterpret_cast<const std::byte*>(written.data()) + written.size());
    const std::optional<assets::heightmap> saved = assets::decode_heightmap(bytes, "tile.heightmap.r16", reason);
    REQUIRE(saved.has_value());
    REQUIRE(saved->resolution == 5u);
    CHECK(saved->at(0, 1) == 10);
    CHECK(saved->at(4, 3) == 31);
    CHECK(saved->at(2, 0) == 3);
    CHECK(saved->at(2, 2) < 32768);
    CHECK(saved->at(1, 2) == 0);
    scenes.quit();
}
