// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <assets/mesh_data.hpp>
#include <assets/skin_bounds.hpp>
#include <assets/vertex.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    // The generated model: a square column, 0.5 wide and 3 tall along +Y,
    // in four rings of four vertices at y = 0, 1, 2 and 3, skinned to a
    // chain of three joints at y = 0, 1 and 2. The bottom ring follows the
    // first joint, the top ring the last, and the two middle rings blend
    // their neighbours half and half. One animation bends the chain: the
    // root sways about X while the two upper joints swing about Z through
    // +-70 degrees and back.
    constexpr std::size_t ring_count = 4;
    constexpr std::size_t ring_size = 4;
    constexpr std::size_t joint_count = 3;
    constexpr float half_width = 0.25f;

    void append(std::vector<std::byte>& buffer, const void* data, std::size_t size)
    {
        const auto* bytes = static_cast<const std::byte*>(data);
        buffer.insert(buffer.end(), bytes, bytes + size);
    }

    template<typename T>
    void append_value(std::vector<std::byte>& buffer, const T& value)
    {
        append(buffer, &value, sizeof(T));
    }

    std::string base64(const std::vector<std::byte>& bytes)
    {
        constexpr const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string text;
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
            text += alphabet[(chunk >> 18) & 63u];
            text += alphabet[(chunk >> 12) & 63u];
            text += i + 1 < bytes.size() ? alphabet[(chunk >> 6) & 63u] : '=';
            text += i + 2 < bytes.size() ? alphabet[chunk & 63u] : '=';
        }
        return text;
    }

    // A unit quaternion as glTF stores it (x, y, z, w): @p degrees about
    // the unit @p axis.
    std::array<float, 4> rotation(float degrees, float ax, float ay, float az)
    {
        const float half = degrees * 3.14159265f / 360.0f;
        const float s = std::sin(half);
        return {ax * s, ay * s, az * s, std::cos(half)};
    }

    // The model as a self-contained .gltf, its one buffer embedded as a
    // base64 data URI.
    std::string skinned_column_gltf()
    {
        std::vector<std::byte> buffer;

        // Positions: ring r at y = r, corners counter-clockwise seen from +Y.
        const std::size_t positions_offset = buffer.size();
        constexpr std::array<std::array<float, 2>, ring_size> corners{{{-half_width, -half_width},
                                                                       {half_width, -half_width},
                                                                       {half_width, half_width},
                                                                       {-half_width, half_width}}};
        for (std::size_t ring = 0; ring < ring_count; ++ring)
        {
            for (const auto& corner : corners)
            {
                const std::array<float, 3> position{corner[0], static_cast<float>(ring), corner[1]};
                append_value(buffer, position);
            }
        }

        // JOINTS_0 (unsigned bytes) and WEIGHTS_0 per ring.
        constexpr std::array<std::array<uint8_t, 4>, ring_count> ring_joints{
            {{0, 0, 0, 0}, {0, 1, 0, 0}, {1, 2, 0, 0}, {2, 0, 0, 0}}};
        constexpr std::array<std::array<float, 4>, ring_count> ring_weights{
            {{1.0f, 0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}}};
        const std::size_t joints_offset = buffer.size();
        for (std::size_t ring = 0; ring < ring_count; ++ring)
        {
            for (std::size_t corner = 0; corner < ring_size; ++corner)
            {
                append_value(buffer, ring_joints[ring]);
            }
        }
        const std::size_t weights_offset = buffer.size();
        for (std::size_t ring = 0; ring < ring_count; ++ring)
        {
            for (std::size_t corner = 0; corner < ring_size; ++corner)
            {
                append_value(buffer, ring_weights[ring]);
            }
        }

        // The column's sides: two triangles per quad between neighbouring
        // rings.
        const std::size_t indices_offset = buffer.size();
        std::size_t index_count = 0;
        for (std::size_t ring = 0; ring + 1 < ring_count; ++ring)
        {
            for (std::size_t corner = 0; corner < ring_size; ++corner)
            {
                const auto a = static_cast<uint16_t>(ring * ring_size + corner);
                const auto b = static_cast<uint16_t>(ring * ring_size + (corner + 1) % ring_size);
                const auto c = static_cast<uint16_t>(b + ring_size);
                const auto d = static_cast<uint16_t>(a + ring_size);
                for (const uint16_t index : {a, b, c, a, c, d})
                {
                    append_value(buffer, index);
                    ++index_count;
                }
            }
        }

        // Inverse bind matrices (column-major): joint j sits at y = j.
        const std::size_t inverse_binds_offset = buffer.size();
        for (std::size_t joint = 0; joint < joint_count; ++joint)
        {
            std::array<float, 16> matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -static_cast<float>(joint), 0, 1};
            append_value(buffer, matrix);
        }

        // The animation: five keys over two seconds.
        const std::size_t times_offset = buffer.size();
        for (const float time : {0.0f, 0.5f, 1.0f, 1.5f, 2.0f})
        {
            append_value(buffer, time);
        }
        const std::size_t sway_offset = buffer.size();
        for (const float degrees : {0.0f, 30.0f, 0.0f, -30.0f, 0.0f})
        {
            append_value(buffer, rotation(degrees, 1.0f, 0.0f, 0.0f));
        }
        const std::size_t swing_offset = buffer.size();
        for (const float degrees : {0.0f, 70.0f, 0.0f, -70.0f, 0.0f})
        {
            append_value(buffer, rotation(degrees, 0.0f, 0.0f, 1.0f));
        }

        const auto view = [](std::size_t offset, std::size_t length)
        {
            return R"({"buffer": 0, "byteOffset": )" + std::to_string(offset) + R"(, "byteLength": )" +
                   std::to_string(length) + "}";
        };

        return R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 3]}],
    "nodes": [{"name": "root", "children": [1]},
              {"name": "middle", "translation": [0, 1, 0], "children": [2]},
              {"name": "tip", "translation": [0, 1, 0]},
              {"name": "column", "mesh": 0, "skin": 0}],
    "skins": [{"joints": [0, 1, 2], "inverseBindMatrices": 4}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}, "indices": 3}]}],
    "animations": [{"name": "bend",
                    "samplers": [{"input": 5, "output": 6}, {"input": 5, "output": 7}],
                    "channels": [{"sampler": 0, "target": {"node": 0, "path": "rotation"}},
                                 {"sampler": 1, "target": {"node": 1, "path": "rotation"}},
                                 {"sampler": 1, "target": {"node": 2, "path": "rotation"}}]}],
    "buffers": [{"byteLength": )" +
               std::to_string(buffer.size()) + R"(, "uri": "data:application/octet-stream;base64,)" + base64(buffer) +
               R"("}],
    "bufferViews": [)" +
               view(positions_offset, joints_offset - positions_offset) + ", " +
               view(joints_offset, weights_offset - joints_offset) + ", " +
               view(weights_offset, indices_offset - weights_offset) + ", " +
               view(indices_offset, inverse_binds_offset - indices_offset) + ", " +
               view(inverse_binds_offset, times_offset - inverse_binds_offset) + ", " +
               view(times_offset, sway_offset - times_offset) + ", " + view(sway_offset, swing_offset - sway_offset) +
               ", " + view(swing_offset, buffer.size() - swing_offset) + R"(],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 16, "type": "VEC3",
                   "min": [-0.25, 0, -0.25], "max": [0.25, 3, 0.25]},
                  {"bufferView": 1, "componentType": 5121, "count": 16, "type": "VEC4"},
                  {"bufferView": 2, "componentType": 5126, "count": 16, "type": "VEC4"},
                  {"bufferView": 3, "componentType": 5123, "count": )" +
               std::to_string(index_count) + R"(, "type": "SCALAR"},
                  {"bufferView": 4, "componentType": 5126, "count": 3, "type": "MAT4"},
                  {"bufferView": 5, "componentType": 5126, "count": 5, "type": "SCALAR", "min": [0], "max": [2]},
                  {"bufferView": 6, "componentType": 5126, "count": 5, "type": "VEC4"},
                  {"bufferView": 7, "componentType": 5126, "count": 5, "type": "VEC4"}]
})";
    }

    // The skeleton runtime::instantiate_gltf builds for a document: every
    // node a joint, posed at rest by its TRS, with the document's skins.
    runtime::animation::skeleton make_skeleton(const assets::gltf_document& document)
    {
        std::vector<runtime::animation::skeleton_joint> joints(document.nodes.size());
        for (std::size_t k = 0; k < document.nodes.size(); ++k)
        {
            const assets::gltf_node& node = document.nodes[k];
            joints[k].name = node.name;
            joints[k].parent = node.parent == assets::gltf_npos ? runtime::animation::no_joint : node.parent;
            joints[k].bind_pose = math::trs{node.translation, node.rotation, node.scale};
        }
        std::vector<runtime::animation::skeleton_skin> skins(document.skins.size());
        for (std::size_t s = 0; s < document.skins.size(); ++s)
        {
            skins[s].joints = document.skins[s].joints;
            skins[s].inverse_bind_matrices = document.skins[s].inverse_bind_matrices;
        }
        return runtime::animation::skeleton{std::move(joints), std::move(skins)};
    }

    runtime::animation::animation_clip make_clip(const assets::gltf_animation& animation)
    {
        std::vector<runtime::animation::joint_track> tracks;
        for (const assets::gltf_node_track& source : animation.tracks)
        {
            runtime::animation::joint_track track;
            track.joint = source.node;
            track.translation = source.translation;
            track.rotation = source.rotation;
            track.scale = source.scale;
            tracks.push_back(std::move(track));
        }
        return runtime::animation::animation_clip{animation.name, std::move(tracks)};
    }

    std::vector<assets::vertex_position_uv_normal_tangent_skin> skin_records(const assets::mesh_data& mesh)
    {
        std::vector<assets::vertex_position_uv_normal_tangent_skin> records(mesh.vertex_bytes.size() /
                                                                            sizeof(records.front()));
        std::memcpy(records.data(), mesh.vertex_bytes.data(), records.size() * sizeof(records.front()));
        return records;
    }

    // Where linear blend skinning puts @p vertex under @p palette, clamping
    // joint indices to the palette as the vertex stage does.
    math::vec3 skin(const assets::vertex_position_uv_normal_tangent_skin& vertex,
                    const std::vector<math::mat4>& palette)
    {
        math::vec4 sum{0.0f, 0.0f, 0.0f, 0.0f};
        for (int k = 0; k < 4; ++k)
        {
            const std::size_t joint =
                std::min<std::size_t>(vertex.joints[static_cast<std::size_t>(k)], palette.size() - 1);
            sum += vertex.weights.data()[k] * (palette[joint] * math::vec4{vertex.pos, 1.0f});
        }
        return math::vec3{sum.x, sum.y, sum.z};
    }

    bool contains(const math::aabb& box, const math::vec3& point)
    {
        constexpr float tolerance = 1e-4f;
        return point.x >= box.min.x - tolerance && point.y >= box.min.y - tolerance &&
               point.z >= box.min.z - tolerance && point.x <= box.max.x + tolerance &&
               point.y <= box.max.y + tolerance && point.z <= box.max.z + tolerance;
    }
} // namespace

TEST_CASE("skin bounds: each joint's bind-pose box holds the vertices it moves")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("skinned_column.gltf", skinned_column_gltf());
    const assets::gltf_document document = assets::import_gltf(file);
    REQUIRE(document.primitives.size() == 1);
    const assets::mesh_data& mesh = document.primitives.front().geometry;
    REQUIRE(mesh.format == assets::vertex_format::position_uv_normal_tangent_skin);

    const std::vector<std::optional<math::aabb>> joints = assets::compute_joint_bounds(mesh);
    REQUIRE(joints.size() == joint_count);
    for (std::size_t joint = 0; joint < joint_count; ++joint)
    {
        REQUIRE(joints[joint].has_value());
        CHECK(joints[joint]->min.x == doctest::Approx(-half_width));
        CHECK(joints[joint]->max.z == doctest::Approx(half_width));
        CHECK(joints[joint]->min.y == doctest::Approx(static_cast<float>(joint)));
        CHECK(joints[joint]->max.y == doctest::Approx(static_cast<float>(joint + 1)));
    }

    // Under the identity palette the mesh sits in its bind pose.
    const std::vector<math::mat4> identity(joint_count, math::mat4{1.0f});
    const std::optional<math::aabb> rest = assets::compute_skinned_bounds(joints, identity);
    REQUIRE(rest.has_value());
    CHECK(rest->min.y == doctest::Approx(0.0f));
    CHECK(rest->max.y == doctest::Approx(3.0f));
}

TEST_CASE("skin bounds: the box under the palette holds every vertex of the animated mesh")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("skinned_column.gltf", skinned_column_gltf());
    const assets::gltf_document document = assets::import_gltf(file);
    REQUIRE(document.primitives.size() == 1);
    REQUIRE(document.animations.size() == 1);
    const assets::mesh_data& mesh = document.primitives.front().geometry;
    const std::vector<assets::vertex_position_uv_normal_tangent_skin> records = skin_records(mesh);
    REQUIRE_FALSE(records.empty());

    const std::vector<std::optional<math::aabb>> joints = assets::compute_joint_bounds(mesh);
    const runtime::animation::skeleton skeleton = make_skeleton(document);
    const runtime::animation::animation_clip clip = make_clip(document.animations.front());
    const math::aabb bind_box = *mesh.compute_bounds();
    constexpr std::size_t mesh_node = 3;

    bool left_bind_box = false;
    std::vector<math::trs> pose;
    std::vector<math::mat4> model;
    std::vector<math::mat4> palette;
    for (int step = 0; step <= 80; ++step)
    {
        const float time = clip.duration() * static_cast<float>(step) / 80.0f;
        pose = skeleton.bind_pose();
        clip.sample(time, pose);
        skeleton.model_matrices(pose, model);
        skeleton.skin_matrices(0, model, mesh_node, palette);
        REQUIRE(palette.size() == joint_count);

        const std::optional<math::aabb> bounds = assets::compute_skinned_bounds(joints, palette);
        REQUIRE(bounds.has_value());
        for (const auto& vertex : records)
        {
            const math::vec3 posed = skin(vertex, palette);
            CHECK(contains(*bounds, posed));
            left_bind_box = left_bind_box || !contains(bind_box, posed);
        }
    }
    // The animation does carry the mesh out of its bind-pose box, which is
    // why that box alone cannot cull it.
    CHECK(left_bind_box);
}

TEST_CASE("skin bounds: an empty palette, rigid geometry and short palettes")
{
    const std::vector<std::optional<math::aabb>> joints{
        math::aabb{math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 1.0f, 1.0f}},
        std::nullopt,
        math::aabb{math::vec3{0.0f, 2.0f, 0.0f}, math::vec3{1.0f, 3.0f, 1.0f}}};

    CHECK_FALSE(assets::compute_skinned_bounds(joints, {}).has_value());
    CHECK_FALSE(assets::compute_skinned_bounds({}, std::vector<math::mat4>{math::mat4{1.0f}}).has_value());

    // A joint past the end of the palette is posed by the last entry.
    const std::vector<math::mat4> palette{math::mat4{1.0f}, math::translate(math::vec3{10.0f, 0.0f, 0.0f})};
    const std::optional<math::aabb> bounds = assets::compute_skinned_bounds(joints, palette);
    REQUIRE(bounds.has_value());
    CHECK(bounds->min.x == doctest::Approx(0.0f));
    CHECK(bounds->max.x == doctest::Approx(11.0f));
    CHECK(bounds->max.y == doctest::Approx(3.0f));

    // Geometry that is not skinned has no joint boxes.
    const std::vector<assets::vertex_position_uv_normal> rigid(3);
    CHECK(assets::compute_joint_bounds(assets::mesh_data::from_vertices(rigid)).empty());
}
