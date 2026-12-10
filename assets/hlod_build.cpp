// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/hlod_build.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>

#include <assets/vertex.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

#include <meshoptimizer.h>
#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;
        namespace math = core::math;

        // The scene format versions this reads (runtime/scene_serializer.hpp).
        constexpr std::int64_t k_oldest_scene_version = 1;
        constexpr std::int64_t k_scene_version = 4;

        // Where a record of @p format keeps its normal; nullopt for a format without one.
        std::optional<std::size_t> normal_offset(vertex_format format)
        {
            switch (format)
            {
            case vertex_format::position_normal:
                return offsetof(vertex_position_normal, normal);
            case vertex_format::position_color_normal:
                return offsetof(vertex_position_color_normal, normal);
            case vertex_format::position_uv_normal:
                return offsetof(vertex_position_uv_normal, normal);
            case vertex_format::position_uv_normal_tangent:
                return offsetof(vertex_position_uv_normal_tangent, normal);
            case vertex_format::position_uv_normal_tangent_skin:
                return offsetof(vertex_position_uv_normal_tangent_skin, normal);
            default:
                return std::nullopt;
            }
        }

        math::vec3 read_vec3(const std::byte* at)
        {
            float values[3];
            std::memcpy(values, at, sizeof(values));
            return math::vec3{values[0], values[1], values[2]};
        }

        // The numbers of @p value, an array of @p count numbers; nullopt otherwise.
        std::optional<std::vector<float>> numbers(const json& value, std::size_t count)
        {
            if (!value.is_array() || value.size() != count)
            {
                return std::nullopt;
            }
            std::vector<float> out;
            out.reserve(count);
            for (const json& entry : value)
            {
                if (!entry.is_number())
                {
                    return std::nullopt;
                }
                out.push_back(entry.get<float>());
            }
            return out;
        }

        // A node's local pose as a matrix; identity for what it leaves out.
        math::mat4 local_matrix(const json& node)
        {
            math::vec3 position{0.0f, 0.0f, 0.0f};
            math::quat rotation{};
            math::vec3 scale{1.0f, 1.0f, 1.0f};
            if (const auto transform = node.find("transform"); transform != node.end() && transform->is_object())
            {
                if (const auto p = transform->find("position"); p != transform->end())
                {
                    if (const auto v = numbers(*p, 3))
                    {
                        position = math::vec3{(*v)[0], (*v)[1], (*v)[2]};
                    }
                }
                if (const auto r = transform->find("rotation"); r != transform->end())
                {
                    if (const auto v = numbers(*r, 4))
                    {
                        rotation = math::normalize(math::quat{(*v)[0], (*v)[1], (*v)[2], (*v)[3]});
                    }
                }
                if (const auto s = transform->find("scale"); s != transform->end())
                {
                    if (const auto v = numbers(*s, 3))
                    {
                        scale = math::vec3{(*v)[0], (*v)[1], (*v)[2]};
                    }
                }
            }
            return math::translate(position) * math::to_mat4(rotation) * math::scale(scale);
        }

        // The GUID an asset reference names its file by: that of a {guid, path} object; empty for a path string.
        std::string reference_guid(const json& value)
        {
            if (value.is_object())
            {
                if (const auto guid = value.find("guid"); guid != value.end() && guid->is_string())
                {
                    return guid->get<std::string>();
                }
            }
            return {};
        }

        // The path an asset reference names: a string, or the path of a {guid, path} object.
        std::string reference_path(const json& value)
        {
            if (value.is_string())
            {
                return value.get<std::string>();
            }
            if (value.is_object())
            {
                if (const auto path = value.find("path"); path != value.end() && path->is_string())
                {
                    return path->get<std::string>();
                }
            }
            return {};
        }

        const json* component_of(const json& node, std::string_view type)
        {
            const auto components = node.find("components");
            if (components == node.end() || !components->is_array())
            {
                return nullptr;
            }
            for (const json& component : *components)
            {
                const auto name = component.find("type");
                if (component.is_object() && name != component.end() && name->is_string() &&
                    name->get<std::string>() == type)
                {
                    return &component;
                }
            }
            return nullptr;
        }

        const json& fields_of(const json& component)
        {
            static const json empty = json::object();
            const auto fields = component.find("fields");
            return fields != component.end() && fields->is_object() ? *fields : empty;
        }

        // Whether @p node moves on its own: a rigid body other than a static one, a character controller, a
        // navigation agent or an animator.
        bool moves(const json& node)
        {
            for (const char* type : {"character_controller", "nav_agent", "animator"})
            {
                if (component_of(node, type) != nullptr)
                {
                    return true;
                }
            }
            const json* body = component_of(node, "rigidbody");
            if (body == nullptr)
            {
                return false;
            }
            const json& fields = fields_of(*body);
            const auto type = fields.find("type");
            return type == fields.end() || !type->is_string() || type->get<std::string>() != "static";
        }

        // The colour, albedo map and transparency of the material description @p material.
        bool read_material(const json* material, hlod_mesh& out)
        {
            if (material == nullptr || !material->is_object())
            {
                return true;
            }
            const json& fields = fields_of(*material);
            if (const auto transparent = fields.find("transparent");
                transparent != fields.end() && transparent->is_boolean() && transparent->get<bool>())
            {
                return false;
            }
            if (const auto base = fields.find("base_color"); base != fields.end())
            {
                if (const auto v = numbers(*base, 4))
                {
                    out.base_color = math::vec4{(*v)[0], (*v)[1], (*v)[2], (*v)[3]};
                }
            }
            if (const auto map = fields.find("albedo_map"); map != fields.end())
            {
                out.albedo_map = reference_path(*map);
                out.albedo_guid = reference_guid(*map);
            }
            return true;
        }

        // The determinant of @p m's upper 3x3: negative for a matrix that mirrors.
        float determinant3(const math::mat4& m)
        {
            const auto at = [&m](int column, int row) { return m.m[column * 4 + row]; };
            return at(0, 0) * (at(1, 1) * at(2, 2) - at(2, 1) * at(1, 2)) -
                   at(1, 0) * (at(0, 1) * at(2, 2) - at(2, 1) * at(0, 2)) +
                   at(2, 0) * (at(0, 1) * at(1, 2) - at(1, 1) * at(0, 2));
        }
    } // namespace

    std::optional<std::vector<hlod_mesh>> collect_hlod_meshes(std::string_view scene_text, std::string* error)
    {
        const auto fail = [error](std::string reason) -> std::optional<std::vector<hlod_mesh>>
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return std::nullopt;
        };
        const json document = json::parse(scene_text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            return fail("not a JSON object");
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() ||
            version->get<std::int64_t>() < k_oldest_scene_version || version->get<std::int64_t>() > k_scene_version)
        {
            return fail("not a scene file of a version this build reads (1 to " + std::to_string(k_scene_version) +
                        ")");
        }
        const auto nodes = document.find("nodes");
        if (nodes == document.end() || !nodes->is_array())
        {
            return fail("the scene has no nodes");
        }

        // Each node's world matrix and whether it is drawn still: active, as its parents are, and moved by
        // nothing of its own or of a parent's. The format lists every parent before its children, so one pass
        // in file order finds each parent placed; a parent listed later, or missing, leaves the node a root.
        struct placed
        {
            math::mat4 world;
            bool active;
            bool still;
        };
        std::unordered_map<std::int64_t, placed> by_id;
        std::vector<hlod_mesh> meshes;
        for (const json& node : *nodes)
        {
            if (!node.is_object())
            {
                continue;
            }
            const auto active = node.find("active");
            placed self{
                local_matrix(node), active == node.end() || !active->is_boolean() || active->get<bool>(), !moves(node)};
            if (const auto parent = node.find("parent"); parent != node.end() && parent->is_number_integer())
            {
                if (const auto up = by_id.find(parent->get<std::int64_t>()); up != by_id.end())
                {
                    self.world = up->second.world * self.world;
                    self.active = self.active && up->second.active;
                    self.still = self.still && up->second.still;
                }
            }
            if (const auto id = node.find("id"); id != node.end() && id->is_number_integer())
            {
                by_id[id->get<std::int64_t>()] = self;
            }
            if (node.contains("prefab") || !self.active || !self.still)
            {
                continue;
            }
            const json* component = component_of(node, "mesh");
            if (component == nullptr)
            {
                continue;
            }
            const json& fields = fields_of(*component);
            hlod_mesh mesh;
            if (const auto reference = fields.find("mesh"); reference != fields.end())
            {
                mesh.reference = reference_path(*reference);
                mesh.guid = reference_guid(*reference);
            }
            if (mesh.reference.empty())
            {
                continue;
            }
            mesh.world = self.world;
            const auto material = fields.find("material");
            if (!read_material(material != fields.end() ? &*material : nullptr, mesh))
            {
                continue;
            }
            meshes.push_back(std::move(mesh));
        }
        return meshes;
    }

    std::optional<cell_hlod> build_cell_hlod(std::string_view scene_text,
                                             const hlod_mesh_loader& load_mesh,
                                             const hlod_color_loader& load_color,
                                             const hlod_options& options,
                                             std::string* error)
    {
        const std::optional<std::vector<hlod_mesh>> sources = collect_hlod_meshes(scene_text, error);
        if (!sources)
        {
            return std::nullopt;
        }

        std::vector<vertex_position_uv_normal_tangent> vertices;
        std::vector<std::uint32_t> indices;
        math::vec4 color_sum{0.0f, 0.0f, 0.0f, 0.0f};
        for (const hlod_mesh& source : *sources)
        {
            const mesh_data* mesh = load_mesh ? load_mesh(source.reference, source.guid) : nullptr;
            if (mesh == nullptr || mesh->vertex_stride < sizeof(math::vec3) || mesh->vertex_bytes.empty())
            {
                continue;
            }
            const std::size_t count = mesh->vertex_bytes.size() / mesh->vertex_stride;
            const std::optional<std::size_t> normal_at = normal_offset(mesh->format);
            const math::mat4 normal_matrix = math::transpose(math::inverse(source.world));
            // A mirroring matrix turns each triangle's winding; the HLOD is drawn with no mirroring of its own, so
            // its triangles are wound back.
            const bool mirrored = determinant3(source.world) < 0.0f;
            const auto base = static_cast<std::uint32_t>(vertices.size());
            for (std::size_t index = 0; index < count; ++index)
            {
                const std::byte* record = mesh->vertex_bytes.data() + index * mesh->vertex_stride;
                const math::vec3 position = read_vec3(record);
                const math::vec4 placed_position = source.world * math::vec4{position.x, position.y, position.z, 1.0f};
                math::vec3 normal{0.0f, 0.0f, 1.0f};
                if (normal_at)
                {
                    const math::vec3 local = read_vec3(record + *normal_at);
                    const math::vec4 turned = normal_matrix * math::vec4{local.x, local.y, local.z, 0.0f};
                    const float length = std::sqrt(turned.x * turned.x + turned.y * turned.y + turned.z * turned.z);
                    if (length > 0.0f)
                    {
                        normal = math::vec3{turned.x / length, turned.y / length, turned.z / length};
                    }
                }
                vertices.push_back({.pos = math::vec3{placed_position.x, placed_position.y, placed_position.z},
                                    .uv = math::vec2{0.0f, 0.0f},
                                    .normal = normal,
                                    .tangent = math::vec4{1.0f, 0.0f, 0.0f, 1.0f}});
            }
            // Only the full level: a mesh's coarser levels follow its full index range.
            const std::size_t full = mesh->indices.empty()
                                         ? count
                                         : (mesh->lods.empty() ? mesh->indices.size() : mesh->lods.front().index_count);
            std::size_t triangles = 0;
            for (std::size_t index = 0; index + 2 < full; index += 3)
            {
                std::uint32_t a = static_cast<std::uint32_t>(index);
                std::uint32_t b = static_cast<std::uint32_t>(index + 1);
                std::uint32_t c = static_cast<std::uint32_t>(index + 2);
                if (!mesh->indices.empty())
                {
                    a = mesh->indices[index];
                    b = mesh->indices[index + 1];
                    c = mesh->indices[index + 2];
                }
                if (mirrored)
                {
                    std::swap(b, c);
                }
                indices.insert(indices.end(), {base + a, base + b, base + c});
                ++triangles;
            }
            math::vec4 color = source.base_color;
            if (!source.albedo_map.empty() && load_color)
            {
                if (const std::optional<math::vec4> mean = load_color(source.albedo_map, source.albedo_guid))
                {
                    color = math::vec4{color.x * mean->x, color.y * mean->y, color.z * mean->z, color.w * mean->w};
                }
            }
            color = color * static_cast<float>(triangles);
            color_sum =
                math::vec4{color_sum.x + color.x, color_sum.y + color.y, color_sum.z + color.z, color_sum.w + color.w};
        }
        if (indices.empty())
        {
            return std::nullopt;
        }

        cell_hlod hlod;
        hlod.source_triangles = indices.size() / 3;
        const float weight = static_cast<float>(hlod.source_triangles);
        hlod.base_color =
            math::vec4{color_sum.x / weight, color_sum.y / weight, color_sum.z / weight, color_sum.w / weight};

        // Simplify; meshes merged side by side keep their own borders, which the regular simplifier may refuse to
        // collapse far enough, so the sloppy one, which ignores the topology, is tried when it stalls and taken
        // only when it does better.
        const float reduction = std::clamp(std::isfinite(options.reduction) ? options.reduction : 1.0f, 1e-6f, 1.0f);
        const float* positions = &vertices.front().pos.x;
        const std::size_t stride = sizeof(vertex_position_uv_normal_tangent);
        const std::size_t by_share = static_cast<std::size_t>(static_cast<double>(hlod.source_triangles) * reduction);
        const std::size_t target = std::max<std::size_t>(1, std::min(by_share, options.max_triangles)) * 3;
        std::vector<std::uint32_t> simplified(indices.size());
        std::size_t kept = meshopt_simplify(simplified.data(),
                                            indices.data(),
                                            indices.size(),
                                            positions,
                                            vertices.size(),
                                            stride,
                                            target,
                                            options.max_error,
                                            0,
                                            nullptr);
        if (kept == 0)
        {
            simplified = indices;
            kept = indices.size();
        }
        if (kept > target * 2)
        {
            std::vector<std::uint32_t> sloppy(indices.size());
            const std::size_t loose = meshopt_simplifySloppy(sloppy.data(),
                                                             indices.data(),
                                                             indices.size(),
                                                             positions,
                                                             vertices.size(),
                                                             stride,
                                                             target,
                                                             options.max_error,
                                                             nullptr);
            if (loose > 0 && loose < kept)
            {
                simplified = std::move(sloppy);
                kept = loose;
            }
        }
        simplified.resize(kept);
        meshopt_optimizeVertexCache(simplified.data(), simplified.data(), simplified.size(), vertices.size());
        // Only the vertices the simplified triangles use, in the order they are first used.
        std::vector<vertex_position_uv_normal_tangent> compact(vertices.size());
        const std::size_t used = meshopt_optimizeVertexFetch(
            compact.data(), simplified.data(), simplified.size(), vertices.data(), vertices.size(), stride);
        compact.resize(used);

        hlod.mesh = mesh_data::from_vertices(compact, std::move(simplified));
        hlod.mesh.bounds = hlod.mesh.compute_bounds();
        return hlod;
    }
} // namespace assets
