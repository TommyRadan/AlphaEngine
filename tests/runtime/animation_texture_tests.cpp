// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/animation_texture.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/vertex.hpp>
#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_textures.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <tests/support/test_support.hpp>

// Animation textures baked from the cook determinism fixture's skinned
// strip (tests/fixtures/cook_determinism/content/models/strip.gltf): two
// joints and two clips, "bend" (one second, the upper joint turning a
// quarter turn) and "sway" (two seconds, the root rocking), checked against
// the CPU animator's pose: the skeleton and clips runtime::gltf_skeleton and
// runtime::gltf_clips build from the same document.

namespace
{
    namespace math = core::math;

    std::filesystem::path strip_path()
    {
        return std::filesystem::path{ALPHAENGINE_SOURCE_DIR} /
               "tests/fixtures/cook_determinism/content/models/strip.gltf";
    }

    const assets::gltf_document& strip()
    {
        static const assets::gltf_document document = assets::import_gltf(strip_path());
        return document;
    }

    assets::animation_texture bake(assets::animation_texture_kind kind, float frame_rate = 30.0f)
    {
        assets::animation_texture_source source;
        source.model = strip_path().generic_string();
        source.clips = {"bend", "sway"};
        source.frame_rate = frame_rate;
        source.kind = kind;
        std::string error;
        std::optional<assets::animation_texture> baked = assets::bake_animation_texture(source, strip(), &error);
        REQUIRE_MESSAGE(baked.has_value(), error);
        return std::move(*baked);
    }

    // The CPU animator's palette for the strip's skin, its clip @p clip at @p time.
    std::vector<math::mat4> animator_palette(std::size_t clip, float time)
    {
        const std::shared_ptr<const runtime::animation::skeleton> skeleton = runtime::gltf_skeleton(strip());
        const auto clips = runtime::gltf_clips(strip());
        REQUIRE(skeleton != nullptr);
        REQUIRE(clip < clips.size());
        std::vector<math::trs> pose = skeleton->bind_pose();
        clips[clip]->sample(time, pose);
        std::vector<math::mat4> model;
        skeleton->model_matrices(pose, model);
        std::vector<math::mat4> palette;
        // The strip's mesh hangs from node 0.
        skeleton->skin_matrices(0, model, 0, palette);
        return palette;
    }

    float largest_difference(const std::vector<math::mat4>& a, const std::vector<math::mat4>& b)
    {
        REQUIRE(a.size() == b.size());
        float largest = 0.0f;
        for (std::size_t entry = 0; entry < a.size(); ++entry)
        {
            for (std::size_t i = 0; i < 16; ++i)
            {
                largest = std::max(largest, std::fabs(a[entry].m[i] - b[entry].m[i]));
            }
        }
        return largest;
    }
} // namespace

TEST_CASE("animation texture: a baked palette sampled at a clip time matches the CPU animator's pose")
{
    const assets::animation_texture texture = bake(assets::animation_texture_kind::palette);
    CHECK(texture.entries == 2);
    CHECK(texture.width == 6);
    REQUIRE(texture.clips.size() == 2);
    CHECK(texture.clips[0].name == "bend");
    CHECK(texture.clips[0].duration == doctest::Approx(1.0f));
    CHECK(texture.clips[0].frame_count == 31);
    CHECK(texture.clips[1].first_frame == 31);
    CHECK(texture.clips[1].frame_count == 61);
    CHECK(texture.height == 92);
    CHECK(texture.find_clip("sway") == 1u);

    std::vector<math::mat4> baked;
    // On a frame the bake holds the animator's palette itself.
    for (const float time : {0.0f, 0.5f, 1.0f})
    {
        assets::sample_animation_palette(texture, 0, time, false, baked);
        CHECK(largest_difference(baked, animator_palette(0, time)) < 1e-5f);
    }
    // Between frames the rows' linear blend stays within a tolerance of the animator's slerp.
    for (const float time : {0.017f, 0.31f, 0.77f})
    {
        assets::sample_animation_palette(texture, 0, time, false, baked);
        CHECK(largest_difference(baked, animator_palette(0, time)) < 2e-3f);
    }
    for (const float time : {0.4f, 1.234f, 1.9f})
    {
        assets::sample_animation_palette(texture, 1, time, false, baked);
        CHECK(largest_difference(baked, animator_palette(1, time)) < 2e-3f);
    }
    // A looping clip wraps; a clip that does not holds its last frame.
    assets::sample_animation_palette(texture, 1, 2.0f + 0.4f, true, baked);
    CHECK(largest_difference(baked, animator_palette(1, 0.4f)) < 2e-3f);
    assets::sample_animation_palette(texture, 0, 3.0f, false, baked);
    CHECK(largest_difference(baked, animator_palette(0, 1.0f)) < 1e-5f);
    CHECK(assets::animation_texture_row(texture.clips[0], 0.5f, false) == doctest::Approx(15.0f));
    CHECK(assets::animation_texture_row(texture.clips[0], -1.0f, false) == doctest::Approx(0.0f));

    // The bend's box holds the strip turned over: its top leans out to the side.
    const math::aabb bend = texture.clips[0].bounds;
    CHECK(bend.min.y == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(bend.max.y == doctest::Approx(1.0f + std::sqrt(1.0f + 0.25f * 0.25f)).epsilon(1e-3));
    CHECK(bend.min.x < -0.9f);
    CHECK(texture.bounds().max.y >= bend.max.y);
}

TEST_CASE("animation texture: a vertex texture holds the mesh skinned at each frame")
{
    const assets::animation_texture texture = bake(assets::animation_texture_kind::vertices, 15.0f);
    const auto& records = strip().primitives.front().geometry;
    const std::size_t vertices = records.vertex_bytes.size() / sizeof(assets::vertex_position_uv_normal_tangent_skin);
    CHECK(texture.entries == vertices);
    CHECK(texture.width == vertices * 2);
    CHECK(texture.clips[0].frame_count == 16);
    const auto* record =
        reinterpret_cast<const assets::vertex_position_uv_normal_tangent_skin*>(records.vertex_bytes.data());
    for (const float time : {0.0f, 0.4f, 1.0f})
    {
        const std::vector<math::mat4> palette = animator_palette(0, time);
        for (std::size_t v = 0; v < vertices; ++v)
        {
            math::mat4 skin{0.0f};
            const float weights[4] = {
                record[v].weights.x, record[v].weights.y, record[v].weights.z, record[v].weights.w};
            for (std::size_t k = 0; k < 4; ++k)
            {
                for (std::size_t i = 0; i < 16; ++i)
                {
                    skin.m[i] += palette[record[v].joints[k]].m[i] * weights[k];
                }
            }
            const math::vec4 expected = skin * math::vec4{record[v].pos.x, record[v].pos.y, record[v].pos.z, 1.0f};
            math::vec3 position;
            math::vec3 normal;
            assets::sample_animation_vertex(texture, 0, time, false, v, position, normal);
            CHECK(position.x == doctest::Approx(expected.x).epsilon(1e-4));
            CHECK(position.y == doctest::Approx(expected.y).epsilon(1e-4));
            CHECK(position.z == doctest::Approx(expected.z).epsilon(1e-4));
            CHECK(std::fabs(normal.z - 1.0f) < 1e-4f);
        }
    }
}

TEST_CASE("animation texture: a clip baked in place keeps its root's bob and loses its drift along the model's ground")
{
    // The strip with a walk: its root joint (node 1) carried a metre along
    // its parent's X and half a metre along its Z over a second, bobbing on
    // the way; once as the file has it, once under an armature turned a
    // quarter turn about X, as a Z-up exporter writes one.
    for (const bool turned : {false, true})
    {
        CAPTURE(turned);
        assets::gltf_document document = strip();
        if (turned)
        {
            assets::gltf_node armature;
            armature.name = "armature";
            armature.rotation = math::quat{0.70710678f, -0.70710678f, 0.0f, 0.0f};
            armature.children = {1};
            document.nodes.push_back(armature);
            document.nodes[1].parent = document.nodes.size() - 1;
        }
        assets::gltf_animation walk;
        walk.name = "walk";
        assets::gltf_node_track root;
        root.node = 1;
        root.translation.keys = {{0.0f, math::vec3{0.0f, 0.0f, 0.0f}},
                                 {0.5f, math::vec3{0.5f, 0.2f, 0.25f}},
                                 {1.0f, math::vec3{1.0f, 0.1f, 0.5f}}};
        walk.tracks.push_back(root);
        document.animations.push_back(walk);

        assets::animation_texture_source source;
        source.model = strip_path().generic_string();
        source.clips = {"walk"};
        std::string error;
        const std::optional<assets::animation_texture> moving =
            assets::bake_animation_texture(source, document, &error);
        REQUIRE_MESSAGE(moving.has_value(), error);
        source.in_place = true;
        const std::optional<assets::animation_texture> on_the_spot =
            assets::bake_animation_texture(source, document, &error);
        REQUIRE_MESSAGE(on_the_spot.has_value(), error);

        // The root's palette entry is its model-space matrix (its inverse
        // bind is the identity, the mesh's node at the origin).
        const auto root_at = [](const assets::animation_texture& texture, float time)
        {
            std::vector<math::mat4> palette;
            assets::sample_animation_palette(texture, 0, time, false, palette);
            REQUIRE(!palette.empty());
            return math::vec3{palette[0].m[12], palette[0].m[13], palette[0].m[14]};
        };
        // The drift is the walk's travel along the model's ground (X and Z,
        // +Y up), whatever the armature turns the joint by.
        const math::vec3 travel = root_at(*moving, 1.0f) - root_at(*moving, 0.0f);
        CHECK(moving->clips[0].drift.x == doctest::Approx(0.0f));
        CHECK(on_the_spot->clips[0].drift.x == doctest::Approx(travel.x));
        CHECK(on_the_spot->clips[0].drift.y == doctest::Approx(0.0f));
        CHECK(on_the_spot->clips[0].drift.z == doctest::Approx(travel.z));
        CHECK(std::fabs(travel.x) + std::fabs(travel.z) > 0.5f);
        for (const float time : {0.0f, 0.25f, 0.5f, 1.0f})
        {
            CAPTURE(time);
            const math::vec3 raw = root_at(*moving, time);
            const math::vec3 placed = root_at(*on_the_spot, time);
            CHECK(placed.x == doctest::Approx(raw.x - travel.x * time).epsilon(1e-4));
            CHECK(placed.z == doctest::Approx(raw.z - travel.z * time).epsilon(1e-4));
            CHECK(placed.y == doctest::Approx(raw.y).epsilon(1e-4));
        }

        // The drift reads back from the binary form.
        const std::optional<assets::animation_texture> read =
            assets::read_animation_texture(assets::write_animation_texture(*on_the_spot), &error);
        REQUIRE_MESSAGE(read.has_value(), error);
        CHECK(read->clips[0].drift.x == doctest::Approx(on_the_spot->clips[0].drift.x));
        CHECK(read->clips[0].drift.z == doctest::Approx(on_the_spot->clips[0].drift.z));
    }

    // The source reads the option, and refuses one that is not a boolean.
    const std::optional<assets::animation_texture_source> parsed = assets::parse_animation_texture_source(
        R"({"format":"alphaengine.animation_texture","version":1,"model":"m.gltf","in_place":true})");
    REQUIRE(parsed.has_value());
    CHECK(parsed->in_place);
    CHECK_FALSE(assets::parse_animation_texture_source(
                    R"({"format":"alphaengine.animation_texture","version":1,"model":"m.gltf","in_place":1})")
                    .has_value());
}

TEST_CASE("animation texture: the binary form reads back the texture written, and a wrong source is refused")
{
    const assets::animation_texture texture = bake(assets::animation_texture_kind::palette);
    const std::vector<std::byte> bytes = assets::write_animation_texture(texture);
    std::string error;
    const std::optional<assets::animation_texture> read = assets::read_animation_texture(bytes, &error);
    REQUIRE_MESSAGE(read.has_value(), error);
    CHECK(read->width == texture.width);
    CHECK(read->height == texture.height);
    CHECK(read->texels == texture.texels);
    REQUIRE(read->clips.size() == 2);
    CHECK(read->clips[1].name == "sway");
    CHECK(read->clips[1].bounds.max.y == texture.clips[1].bounds.max.y);
    CHECK_FALSE(assets::read_animation_texture(std::span<const std::byte>{bytes}.first(bytes.size() - 4)).has_value());

    // Version 1 has no drift after each clip's bounds: the same texture,
    // written that way, reads back with none.
    std::vector<std::byte> first_version;
    const auto copy = [&](std::size_t begin, std::size_t count)
    { first_version.insert(first_version.end(), bytes.begin() + begin, bytes.begin() + begin + count); };
    const auto u32_at = [&](std::size_t at)
    {
        std::uint32_t value = 0;
        std::memcpy(&value, bytes.data() + at, sizeof(value));
        return value;
    };
    // The magic, then the version, then the header and the clip count.
    copy(0, 4);
    const std::uint32_t version = 1;
    const auto* version_bytes = reinterpret_cast<const std::byte*>(&version);
    first_version.insert(first_version.end(), version_bytes, version_bytes + sizeof(version));
    copy(8, 24);
    std::size_t at = 32;
    for (std::size_t clip = 0; clip < texture.clips.size(); ++clip)
    {
        // Its name, duration, frames and bounds; its drift left out.
        const std::size_t kept = 4 + u32_at(at) + 4 + 4 + 4 + 24;
        copy(at, kept);
        at += kept + 12;
    }
    copy(at, bytes.size() - at);
    const std::optional<assets::animation_texture> old = assets::read_animation_texture(first_version, &error);
    REQUIRE_MESSAGE(old.has_value(), error);
    CHECK(old->texels == texture.texels);
    REQUIRE(old->clips.size() == 2);
    CHECK(old->clips[1].name == "sway");
    CHECK(old->clips[1].bounds.max.y == texture.clips[1].bounds.max.y);
    CHECK(old->clips[1].drift.x == 0.0f);

    const std::optional<assets::animation_texture_source> source = assets::parse_animation_texture_source(
        R"({"format": "alphaengine.animation_texture", "version": 1, "model": "models/strip.gltf",
            "mesh": "strip", "clips": ["bend"], "frame_rate": 12, "kind": "vertices"})");
    REQUIRE(source.has_value());
    CHECK(source->mesh == "strip");
    CHECK(source->clips == std::vector<std::string>{"bend"});
    CHECK(source->frame_rate == doctest::Approx(12.0f));
    CHECK(source->kind == assets::animation_texture_kind::vertices);
    for (const char* wrong :
         {R"({"format": "alphaengine.animation_texture", "version": 1})",
          R"({"format": "alphaengine.animation_texture", "version": 2, "model": "m"})",
          R"({"format": "alphaengine.animation_texture", "version": 1, "model": "m", "frame_rate": 0})",
          R"({"format": "alphaengine.animation_texture", "version": 1, "model": "m", "kind": "bones"})"})
    {
        CHECK_FALSE(assets::parse_animation_texture_source(wrong, "test", &error).has_value());
    }

    assets::animation_texture_source missing;
    missing.clips = {"dance"};
    CHECK_FALSE(assets::bake_animation_texture(missing, strip(), &error).has_value());
    CHECK(error.find("dance") != std::string::npos);
    missing.clips.clear();
    missing.mesh = "nobody";
    CHECK_FALSE(assets::bake_animation_texture(missing, strip(), &error).has_value());
}

TEST_CASE("animation texture: a loose source loads baked from its model, once while held")
{
    tests::temporary_directory directory;
    const std::filesystem::path source =
        directory.write_file("strip.animtex.json",
                             R"({"format": "alphaengine.animation_texture", "version": 1, "model": ")" +
                                 strip_path().generic_string() + R"(", "clips": ["sway"]})");
    std::string error;
    const std::shared_ptr<const assets::animation_texture> loaded =
        runtime::animation::load_animation_texture(source.generic_string(), nullptr, &error);
    REQUIRE_MESSAGE(loaded != nullptr, error);
    CHECK(loaded->clips.size() == 1);
    CHECK(runtime::animation::load_animation_texture(source.generic_string()) == loaded);
    CHECK(runtime::animation::load_animation_texture(
              (directory.path() / "missing.animtex.json").generic_string(), nullptr, &error) == nullptr);
    CHECK_FALSE(error.empty());
}
