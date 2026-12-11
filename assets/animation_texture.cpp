// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/animation_texture.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/gltf_importer.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        // The binary form's magic, "AANT", and its version.
        constexpr std::uint32_t k_magic = 0x544e4141u;
        constexpr std::uint32_t k_version = 2;

        bool fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        }

        // The drift a baked-in-place clip takes off a joint and everything
        // under it: the joint, and how far along the model's ground per
        // second of the clip, in the model's space.
        struct root_drift
        {
            std::size_t node{gltf_npos};
            math::vec3 per_second{};
        };

        // Every node's model-space matrix (in the file's space) with the
        // channels @p animation drives sampled at @p time over the nodes' own
        // poses, as the CPU animator poses its skeleton, less @p drift's
        // travel by @p time.

        void pose_nodes(const gltf_document& document,
                        const gltf_animation& animation,
                        float time,
                        const root_drift& drift,
                        std::vector<math::mat4>& out)
        {
            std::vector<math::trs> local(document.nodes.size());
            for (std::size_t node = 0; node < document.nodes.size(); ++node)
            {
                const gltf_node& source = document.nodes[node];
                local[node] = math::trs{source.translation, source.rotation, source.scale};
            }
            for (const gltf_node_track& track : animation.tracks)
            {
                if (track.node >= local.size())
                {
                    continue;
                }
                math::trs& pose = local[track.node];
                if (!track.translation.empty())
                {
                    pose.translation = track.translation.sample(time);
                }
                if (!track.rotation.empty())
                {
                    pose.rotation = track.rotation.sample(time);
                }
                if (!track.scale.empty())
                {
                    pose.scale = track.scale.sample(time);
                }
            }
            // Parents ahead of children: compose by walking down from the roots.
            out.assign(document.nodes.size(), math::mat4{});
            std::vector<bool> done(document.nodes.size(), false);
            const auto compose = [&](auto&& self, std::size_t node, std::size_t depth) -> void
            {
                if (done[node] || depth > document.nodes.size())
                {
                    return;
                }
                const std::size_t parent = document.nodes[node].parent;
                const math::mat4 matrix = math::to_mat4(local[node]);
                if (parent != gltf_npos && parent < document.nodes.size())
                {
                    self(self, parent, depth + 1);
                    out[node] = out[parent] * matrix;
                }
                else
                {
                    out[node] = matrix;
                }
                done[node] = true;
            };
            for (std::size_t node = 0; node < document.nodes.size(); ++node)
            {
                compose(compose, node, 0);
            }
            if (drift.node == gltf_npos || drift.node >= document.nodes.size())
            {
                return;
            }
            // The joint and every node under it move back by the travel.
            const math::mat4 back = math::translate(-(drift.per_second * time));
            for (std::size_t node = 0; node < document.nodes.size(); ++node)
            {
                std::size_t above = node;
                for (std::size_t depth = 0; above != gltf_npos && above != drift.node && depth <= document.nodes.size();
                     ++depth)
                {
                    above = document.nodes[above].parent;
                }
                if (above == drift.node)
                {
                    out[node] = back * out[node];
                }
            }
        }

        // The palette of @p skin for nodes posed as @p model, in the space of the node @p mesh.
        void skin_palette(const gltf_skin& skin,
                          std::span<const math::mat4> model,
                          std::size_t mesh,
                          std::vector<math::mat4>& out)
        {
            const math::mat4 to_mesh = math::inverse(model[mesh]);
            out.resize(skin.joints.size());
            for (std::size_t entry = 0; entry < skin.joints.size(); ++entry)
            {
                const std::size_t joint = skin.joints[entry];
                if (joint >= model.size())
                {
                    out[entry] = math::mat4{};
                    continue;
                }
                const math::mat4 inverse_bind =
                    entry < skin.inverse_bind_matrices.size() ? skin.inverse_bind_matrices[entry] : math::mat4{};
                out[entry] = to_mesh * model[joint] * inverse_bind;
            }
        }

        // The skinned records of a primitive.
        std::span<const vertex_position_uv_normal_tangent_skin> skinned_records(const gltf_primitive& primitive)
        {
            const mesh_data& geometry = primitive.geometry;
            if (!primitive.skinned || geometry.format != vertex_format::position_uv_normal_tangent_skin ||
                geometry.vertex_stride != sizeof(vertex_position_uv_normal_tangent_skin))
            {
                return {};
            }
            return {reinterpret_cast<const vertex_position_uv_normal_tangent_skin*>( // NOLINT(*-reinterpret-cast)
                        geometry.vertex_bytes.data()),
                    geometry.vertex_bytes.size() / sizeof(vertex_position_uv_normal_tangent_skin)};
        }

        // @p record skinned by @p palette: its position and normal.
        void skin_vertex(const vertex_position_uv_normal_tangent_skin& record,
                         std::span<const math::mat4> palette,
                         math::vec3& position,
                         math::vec3& normal)
        {
            math::mat4 skin{0.0f};
            float total = 0.0f;
            const std::array<float, 4> weights{record.weights.x, record.weights.y, record.weights.z, record.weights.w};
            for (std::size_t k = 0; k < 4; ++k)
            {
                const float weight = weights[k];
                const std::size_t joint = record.joints[k];
                if (weight <= 0.0f || joint >= palette.size())
                {
                    continue;
                }
                for (std::size_t i = 0; i < 16; ++i)
                {
                    skin.m[i] += palette[joint].m[i] * weight;
                }
                total += weight;
            }
            if (total <= 0.0f)
            {
                skin = math::mat4{};
            }
            const math::vec4 moved = skin * math::vec4{record.pos.x, record.pos.y, record.pos.z, 1.0f};
            const math::vec4 turned = skin * math::vec4{record.normal.x, record.normal.y, record.normal.z, 0.0f};
            position = math::vec3{moved.x, moved.y, moved.z};
            const float length = std::sqrt(turned.x * turned.x + turned.y * turned.y + turned.z * turned.z);
            normal = length > 0.0f ? math::vec3{turned.x / length, turned.y / length, turned.z / length}
                                   : math::vec3{0.0f, 0.0f, 1.0f};
        }

        // The node the source's mesh names, and its skin; none when the document has no such skinned node.
        struct mesh_choice
        {
            std::size_t node{gltf_npos};
            std::size_t skin{gltf_npos};
            std::vector<std::size_t> primitives;
        };

        mesh_choice choose_mesh(const animation_texture_source& source, const gltf_document& document)
        {
            mesh_choice chosen;
            for (std::size_t node = 0; node < document.nodes.size(); ++node)
            {
                const gltf_node& candidate = document.nodes[node];
                if (!source.mesh.empty() && candidate.name != source.mesh)
                {
                    continue;
                }
                if (candidate.skin == gltf_npos || candidate.skin >= document.skins.size())
                {
                    continue;
                }
                std::vector<std::size_t> skinned;
                for (const std::size_t primitive : candidate.primitives)
                {
                    if (primitive < document.primitives.size() &&
                        !skinned_records(document.primitives[primitive]).empty())
                    {
                        skinned.push_back(primitive);
                    }
                }
                if (skinned.empty())
                {
                    continue;
                }
                chosen.node = node;
                chosen.skin = candidate.skin;
                chosen.primitives = std::move(skinned);
                return chosen;
            }
            return chosen;
        }

        // A little-endian writer and reader of the binary form.
        struct writer
        {
            std::vector<std::byte> bytes;

            void raw(const void* data, std::size_t size)
            {
                const auto* begin = static_cast<const std::byte*>(data);
                bytes.insert(bytes.end(), begin, begin + size);
            }
            void u32(std::uint32_t value)
            {
                raw(&value, sizeof(value));
            }
            void f32(float value)
            {
                raw(&value, sizeof(value));
            }
            void text(const std::string& value)
            {
                u32(static_cast<std::uint32_t>(value.size()));
                raw(value.data(), value.size());
            }
        };

        struct reader
        {
            std::span<const std::byte> bytes;
            std::size_t at{0};
            bool ok{true};

            void raw(void* data, std::size_t size)
            {
                if (!ok || size > bytes.size() - at)
                {
                    ok = false;
                    return;
                }
                std::memcpy(data, bytes.data() + at, size);
                at += size;
            }
            std::uint32_t u32()
            {
                std::uint32_t value = 0;
                raw(&value, sizeof(value));
                return value;
            }
            float f32()
            {
                float value = 0.0f;
                raw(&value, sizeof(value));
                return value;
            }
            std::string text()
            {
                const std::uint32_t size = u32();
                if (!ok || size > bytes.size() - at)
                {
                    ok = false;
                    return {};
                }
                std::string value(size, '\0');
                raw(value.data(), size);
                return value;
            }
        };

        // The texel @p x of row @p row of @p texture.
        const float* texel(const animation_texture& texture, std::uint32_t row, std::uint32_t x)
        {
            return texture.texels.data() + (static_cast<std::size_t>(row) * texture.width + x) * 4;
        }
    } // namespace

    std::optional<animation_texture_source>
    parse_animation_texture_source(std::string_view text, std::string_view label, std::string* error)
    {
        const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
        if (json.is_discarded() || !json.is_object())
        {
            fail(error, "not a JSON object");
            return std::nullopt;
        }
        for (const auto& [key, value] : json.items())
        {
            if (key != "format" && key != "version" && key != "model" && key != "mesh" && key != "clips" &&
                key != "frame_rate" && key != "kind" && key != "in_place")
            {
                LOG_WRN("%.*s: the key '%s' is not one the format lists",
                        static_cast<int>(label.size()),
                        label.data(),
                        key.c_str());
            }
        }
        if (json.value("format", std::string{}) != animation_texture_format)
        {
            fail(error, "its 'format' is not \"" + std::string{animation_texture_format} + "\"");
            return std::nullopt;
        }
        if (!json.contains("version") || !json["version"].is_number_integer() ||
            json["version"].get<int>() != animation_texture_version)
        {
            fail(error, "its 'version' is not " + std::to_string(animation_texture_version));
            return std::nullopt;
        }
        animation_texture_source source;
        const auto model = json.find("model");
        if (model == json.end() || !model->is_string() || model->get<std::string>().empty())
        {
            fail(error, "it needs 'model', the path or GUID of a model");
            return std::nullopt;
        }
        source.model = model->get<std::string>();
        if (const auto mesh = json.find("mesh"); mesh != json.end())
        {
            if (!mesh->is_string())
            {
                fail(error, "its 'mesh' is not a node's name");
                return std::nullopt;
            }
            source.mesh = mesh->get<std::string>();
        }
        if (const auto clips = json.find("clips"); clips != json.end())
        {
            if (!clips->is_array())
            {
                fail(error, "its 'clips' is not a list of animation names");
                return std::nullopt;
            }
            for (const nlohmann::json& clip : *clips)
            {
                if (!clip.is_string() || clip.get<std::string>().empty())
                {
                    fail(error, "its 'clips' holds something that is not an animation's name");
                    return std::nullopt;
                }
                source.clips.push_back(clip.get<std::string>());
            }
        }
        if (const auto rate = json.find("frame_rate"); rate != json.end())
        {
            if (!rate->is_number() || rate->get<double>() < 1.0 || rate->get<double>() > 240.0)
            {
                fail(error, "its 'frame_rate' is not a number from 1 to 240");
                return std::nullopt;
            }
            source.frame_rate = rate->get<float>();
        }
        if (const auto kind = json.find("kind"); kind != json.end())
        {
            if (!kind->is_string() || (*kind != "palette" && *kind != "vertices"))
            {
                fail(error, "its 'kind' is not \"palette\" or \"vertices\"");
                return std::nullopt;
            }
            source.kind = *kind == "palette" ? animation_texture_kind::palette : animation_texture_kind::vertices;
        }
        if (const auto in_place = json.find("in_place"); in_place != json.end())
        {
            if (!in_place->is_boolean())
            {
                fail(error, "its 'in_place' is not true or false");
                return std::nullopt;
            }
            source.in_place = in_place->get<bool>();
        }
        return source;
    }

    std::optional<std::size_t> animation_texture::find_clip(std::string_view name) const noexcept
    {
        for (std::size_t index = 0; index < clips.size(); ++index)
        {
            if (clips[index].name == name)
            {
                return index;
            }
        }
        return std::nullopt;
    }

    math::aabb animation_texture::bounds() const noexcept
    {
        if (clips.empty())
        {
            return {};
        }
        math::aabb box = clips.front().bounds;
        for (const animation_texture_clip& clip : clips)
        {
            box = math::merge(box, clip.bounds);
        }
        return box;
    }

    std::optional<animation_texture>
    bake_animation_texture(const animation_texture_source& source, const gltf_document& document, std::string* error)
    {
        const mesh_choice mesh = choose_mesh(source, document);
        if (mesh.node == gltf_npos)
        {
            fail(error,
                 source.mesh.empty() ? std::string{"the model has no node drawing skinned geometry"}
                                     : "the model has no node '" + source.mesh + "' drawing skinned geometry");
            return std::nullopt;
        }
        const gltf_skin& skin = document.skins[mesh.skin];

        // The animations baked, in the source's order.
        std::vector<const gltf_animation*> animations;
        if (source.clips.empty())
        {
            for (const gltf_animation& animation : document.animations)
            {
                animations.push_back(&animation);
            }
        }
        for (const std::string& name : source.clips)
        {
            const auto found =
                std::find_if(document.animations.begin(),
                             document.animations.end(),
                             [&name](const gltf_animation& animation) { return animation.name == name; });
            if (found == document.animations.end())
            {
                fail(error, "the model has no animation '" + name + "'");
                return std::nullopt;
            }
            animations.push_back(&*found);
        }
        if (animations.empty())
        {
            fail(error, "the model has no animation to bake");
            return std::nullopt;
        }

        animation_texture texture;
        texture.kind = source.kind;
        texture.frame_rate = source.frame_rate;
        const std::span<const vertex_position_uv_normal_tangent_skin> first =
            skinned_records(document.primitives[mesh.primitives.front()]);
        if (source.kind == animation_texture_kind::palette)
        {
            texture.entries = static_cast<std::uint32_t>(skin.joints.size());
            texture.width = texture.entries * 3;
        }
        else
        {
            if (first.size() > max_animation_texture_vertices)
            {
                fail(error,
                     "the mesh's primitive has " + std::to_string(first.size()) + " vertices, more than the " +
                         std::to_string(max_animation_texture_vertices) + " a vertex texture holds");
                return std::nullopt;
            }
            texture.entries = static_cast<std::uint32_t>(first.size());
            texture.width = texture.entries * 2;
        }
        if (texture.width == 0 || texture.width > max_animation_texture_size)
        {
            fail(error, "the texture would be " + std::to_string(texture.width) + " texels across");
            return std::nullopt;
        }

        for (const gltf_animation* animation : animations)
        {
            float duration = 0.0f;
            for (const gltf_node_track& track : animation->tracks)
            {
                duration = std::max(
                    {duration, track.translation.end_time(), track.rotation.end_time(), track.scale.end_time()});
            }
            animation_texture_clip clip;
            clip.name = animation->name;
            clip.duration = duration;
            clip.first_frame = texture.height;
            clip.frame_count =
                std::max(2u, static_cast<std::uint32_t>(std::ceil(duration * source.frame_rate - 1e-4f)) + 1u);
            texture.height += clip.frame_count;
            texture.clips.push_back(std::move(clip));
        }
        if (texture.height > max_animation_texture_size)
        {
            fail(error,
                 "the clips take " + std::to_string(texture.height) + " rows, more than the " +
                     std::to_string(max_animation_texture_size) + " a texture holds");
            return std::nullopt;
        }

        // The skin's root joint, which a clip baked in place holds on the spot.
        std::size_t root_joint = gltf_npos;
        if (source.in_place)
        {
            for (const std::size_t joint : skin.joints)
            {
                if (joint == gltf_npos || joint >= document.nodes.size())
                {
                    continue;
                }
                const std::size_t parent = document.nodes[joint].parent;
                if (std::find(skin.joints.begin(), skin.joints.end(), parent) == skin.joints.end())
                {
                    root_joint = joint;
                    break;
                }
            }
        }

        texture.texels.assign(static_cast<std::size_t>(texture.width) * texture.height * 4, 0.0f);
        std::vector<math::mat4> model;
        std::vector<math::mat4> palette;
        for (std::size_t c = 0; c < animations.size(); ++c)
        {
            animation_texture_clip& clip = texture.clips[c];
            root_drift drift;
            if (root_joint != gltf_npos && clip.duration > 0.0f)
            {
                // Where the clip takes the root joint in the model's space,
                // from its first frame to its last, along the ground (glTF's
                // +Y is up), whatever the joint's parents turn it by.
                pose_nodes(document, *animations[c], 0.0f, drift, model);
                const math::vec3 start{model[root_joint].m[12], model[root_joint].m[13], model[root_joint].m[14]};
                pose_nodes(document, *animations[c], clip.duration, drift, model);
                const math::vec3 end{model[root_joint].m[12], model[root_joint].m[13], model[root_joint].m[14]};
                drift.node = root_joint;
                drift.per_second = math::vec3{end.x - start.x, 0.0f, end.z - start.z} / clip.duration;
                clip.drift = drift.per_second;
            }
            bool first_box = true;
            for (std::uint32_t frame = 0; frame < clip.frame_count; ++frame)
            {
                const float time =
                    frame + 1 == clip.frame_count ? clip.duration : static_cast<float>(frame) * clip.frame_step();
                pose_nodes(document, *animations[c], time, drift, model);
                skin_palette(skin, model, mesh.node, palette);
                float* row =
                    texture.texels.data() + static_cast<std::size_t>(clip.first_frame + frame) * texture.width * 4;
                if (texture.kind == animation_texture_kind::palette)
                {
                    for (std::size_t entry = 0; entry < palette.size(); ++entry)
                    {
                        // Column-major storage: row r of the matrix is (m[r], m[4 + r], m[8 + r], m[12 + r]).
                        for (std::size_t r = 0; r < 3; ++r)
                        {
                            float* out = row + (entry * 3 + r) * 4;
                            for (std::size_t column = 0; column < 4; ++column)
                            {
                                out[column] = palette[entry].m[column * 4 + r];
                            }
                        }
                    }
                }
                for (std::size_t p = 0; p < mesh.primitives.size(); ++p)
                {
                    const std::span<const vertex_position_uv_normal_tangent_skin> records =
                        skinned_records(document.primitives[mesh.primitives[p]]);
                    for (std::size_t v = 0; v < records.size(); ++v)
                    {
                        math::vec3 position;
                        math::vec3 normal;
                        skin_vertex(records[v], palette, position, normal);
                        clip.bounds = first_box ? math::aabb{position, position} : math::merge(clip.bounds, position);
                        first_box = false;
                        if (texture.kind == animation_texture_kind::vertices && p == 0)
                        {
                            float* out = row + v * 8;
                            out[0] = position.x;
                            out[1] = position.y;
                            out[2] = position.z;
                            out[3] = 1.0f;
                            out[4] = normal.x;
                            out[5] = normal.y;
                            out[6] = normal.z;
                            out[7] = 0.0f;
                        }
                    }
                }
            }
        }
        return texture;
    }

    float animation_texture_row(const animation_texture_clip& clip, float time, bool loop) noexcept
    {
        if (clip.frame_count < 2 || clip.duration <= 0.0f || !std::isfinite(time))
        {
            return 0.0f;
        }
        float t = time;
        if (loop)
        {
            t = std::fmod(t, clip.duration);
            t = t < 0.0f ? t + clip.duration : t;
        }
        t = std::clamp(t, 0.0f, clip.duration);
        return std::min(t / clip.frame_step(), static_cast<float>(clip.frame_count - 1));
    }

    void sample_animation_palette(
        const animation_texture& texture, std::size_t clip, float time, bool loop, std::vector<math::mat4>& out)
    {
        out.clear();
        if (texture.kind != animation_texture_kind::palette || clip >= texture.clips.size())
        {
            return;
        }
        const animation_texture_clip& chosen = texture.clips[clip];
        const float row = animation_texture_row(chosen, time, loop);
        const auto f0 = static_cast<std::uint32_t>(std::floor(row));
        const std::uint32_t f1 = std::min(f0 + 1, chosen.frame_count - 1);
        const float blend = row - static_cast<float>(f0);
        out.resize(texture.entries);
        for (std::uint32_t entry = 0; entry < texture.entries; ++entry)
        {
            math::mat4 matrix{};
            for (std::uint32_t r = 0; r < 3; ++r)
            {
                const float* a = texel(texture, chosen.first_frame + f0, entry * 3 + r);
                const float* b = texel(texture, chosen.first_frame + f1, entry * 3 + r);
                for (std::size_t column = 0; column < 4; ++column)
                {
                    matrix.m[column * 4 + r] = a[column] + (b[column] - a[column]) * blend;
                }
            }
            out[entry] = matrix;
        }
    }

    void sample_animation_vertex(const animation_texture& texture,
                                 std::size_t clip,
                                 float time,
                                 bool loop,
                                 std::size_t vertex,
                                 math::vec3& position,
                                 math::vec3& normal)
    {
        position = math::vec3{0.0f, 0.0f, 0.0f};
        normal = math::vec3{0.0f, 0.0f, 1.0f};
        if (texture.kind != animation_texture_kind::vertices || clip >= texture.clips.size() ||
            vertex >= texture.entries)
        {
            return;
        }
        const animation_texture_clip& chosen = texture.clips[clip];
        const float row = animation_texture_row(chosen, time, loop);
        const auto f0 = static_cast<std::uint32_t>(std::floor(row));
        const std::uint32_t f1 = std::min(f0 + 1, chosen.frame_count - 1);
        const float blend = row - static_cast<float>(f0);
        const auto x = static_cast<std::uint32_t>(vertex * 2);
        const auto mix = [&](std::uint32_t at, std::size_t component)
        {
            const float a = texel(texture, chosen.first_frame + f0, at)[component];
            const float b = texel(texture, chosen.first_frame + f1, at)[component];
            return a + (b - a) * blend;
        };
        position = math::vec3{mix(x, 0), mix(x, 1), mix(x, 2)};
        const math::vec3 n{mix(x + 1, 0), mix(x + 1, 1), mix(x + 1, 2)};
        const float length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        normal = length > 0.0f ? math::vec3{n.x / length, n.y / length, n.z / length} : normal;
    }

    std::vector<std::byte> write_animation_texture(const animation_texture& texture)
    {
        writer out;
        out.u32(k_magic);
        out.u32(k_version);
        out.u32(texture.kind == animation_texture_kind::palette ? 0u : 1u);
        out.u32(texture.width);
        out.u32(texture.height);
        out.u32(texture.entries);
        out.f32(texture.frame_rate);
        out.u32(static_cast<std::uint32_t>(texture.clips.size()));
        for (const animation_texture_clip& clip : texture.clips)
        {
            out.text(clip.name);
            out.f32(clip.duration);
            out.u32(clip.first_frame);
            out.u32(clip.frame_count);
            out.raw(&clip.bounds.min, sizeof(math::vec3));
            out.raw(&clip.bounds.max, sizeof(math::vec3));
            out.raw(&clip.drift, sizeof(math::vec3));
        }
        out.raw(texture.texels.data(), texture.texels.size() * sizeof(float));
        return std::move(out.bytes);
    }

    std::optional<animation_texture> read_animation_texture(std::span<const std::byte> bytes, std::string* error)
    {
        reader in{bytes};
        if (in.u32() != k_magic || !in.ok)
        {
            fail(error, "not an animation texture");
            return std::nullopt;
        }
        // Version 1 carried no drift: its clips were never baked in place.
        const std::uint32_t version = in.u32();
        if (version != 1 && version != k_version)
        {
            fail(error, "an animation texture of another version");
            return std::nullopt;
        }
        animation_texture texture;
        const std::uint32_t kind = in.u32();
        texture.kind = kind == 0 ? animation_texture_kind::palette : animation_texture_kind::vertices;
        texture.width = in.u32();
        texture.height = in.u32();
        texture.entries = in.u32();
        texture.frame_rate = in.f32();
        const std::uint32_t clip_count = in.u32();
        if (!in.ok || kind > 1 || texture.width > max_animation_texture_size ||
            texture.height > max_animation_texture_size || clip_count > texture.height)
        {
            fail(error, "a malformed animation texture");
            return std::nullopt;
        }
        for (std::uint32_t c = 0; c < clip_count && in.ok; ++c)
        {
            animation_texture_clip clip;
            clip.name = in.text();
            clip.duration = in.f32();
            clip.first_frame = in.u32();
            clip.frame_count = in.u32();
            in.raw(&clip.bounds.min, sizeof(math::vec3));
            in.raw(&clip.bounds.max, sizeof(math::vec3));
            if (version >= 2)
            {
                in.raw(&clip.drift, sizeof(math::vec3));
            }
            if (clip.frame_count < 2 || clip.first_frame > texture.height ||
                clip.frame_count > texture.height - clip.first_frame)
            {
                in.ok = false;
            }
            texture.clips.push_back(std::move(clip));
        }
        texture.texels.resize(static_cast<std::size_t>(texture.width) * texture.height * 4);
        in.raw(texture.texels.data(), texture.texels.size() * sizeof(float));
        if (!in.ok || in.at != bytes.size())
        {
            fail(error, "a malformed animation texture");
            return std::nullopt;
        }
        return texture;
    }
} // namespace assets
