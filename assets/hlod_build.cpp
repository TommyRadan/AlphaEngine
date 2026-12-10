// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/hlod_build.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <assets/bvh.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/tangent.hpp>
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

        // The colour, roughness, metalness, albedo and ORM maps and transparency of the material description
        // @p material.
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
            if (const auto map = fields.find("orm_map"); map != fields.end())
            {
                out.orm_map = reference_path(*map);
                out.orm_guid = reference_guid(*map);
            }
            if (const auto roughness = fields.find("roughness"); roughness != fields.end() && roughness->is_number())
            {
                out.roughness = roughness->get<float>();
            }
            if (const auto metalness = fields.find("metalness"); metalness != fields.end() && metalness->is_number())
            {
                out.metalness = metalness->get<float>();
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

    namespace
    {
        // The meshes of a cell merged in world space: their records (position, the source's own texture
        // coordinates and normal), their triangles and, per triangle, the source it came from.
        struct merged_meshes
        {
            std::vector<hlod_mesh> sources;
            std::vector<vertex_position_uv_normal_tangent> vertices;
            std::vector<std::uint32_t> indices;
            std::vector<std::uint32_t> triangle_source;
            // Per source, the triangles it gave.
            std::vector<std::size_t> source_triangles;
        };

        // Where a record of @p format keeps its texture coordinates; nullopt for a format without them.
        std::optional<std::size_t> uv_offset(vertex_format format)
        {
            switch (format)
            {
            case vertex_format::position_uv:
                return offsetof(vertex_position_uv, uv);
            case vertex_format::position_uv_normal:
                return offsetof(vertex_position_uv_normal, uv);
            case vertex_format::position_uv_normal_tangent:
                return offsetof(vertex_position_uv_normal_tangent, uv);
            case vertex_format::position_uv_normal_tangent_skin:
                return offsetof(vertex_position_uv_normal_tangent_skin, uv);
            default:
                return std::nullopt;
            }
        }

        std::optional<merged_meshes>
        merge_meshes(std::string_view scene_text, const hlod_mesh_loader& load_mesh, std::string* error)
        {
            std::optional<std::vector<hlod_mesh>> sources = collect_hlod_meshes(scene_text, error);
            if (!sources)
            {
                return std::nullopt;
            }
            merged_meshes merged;
            merged.sources = std::move(*sources);
            merged.source_triangles.assign(merged.sources.size(), 0);
            for (std::size_t which = 0; which < merged.sources.size(); ++which)
            {
                const hlod_mesh& source = merged.sources[which];
                const mesh_data* mesh = load_mesh ? load_mesh(source.reference, source.guid) : nullptr;
                if (mesh == nullptr || mesh->vertex_stride < sizeof(math::vec3) || mesh->vertex_bytes.empty())
                {
                    continue;
                }
                const std::size_t count = mesh->vertex_bytes.size() / mesh->vertex_stride;
                const std::optional<std::size_t> normal_at = normal_offset(mesh->format);
                const std::optional<std::size_t> uv_at = uv_offset(mesh->format);
                const math::mat4 normal_matrix = math::transpose(math::inverse(source.world));
                // A mirroring matrix turns each triangle's winding; the HLOD is drawn with no mirroring of its
                // own, so its triangles are wound back.
                const bool mirrored = determinant3(source.world) < 0.0f;
                const auto base = static_cast<std::uint32_t>(merged.vertices.size());
                for (std::size_t index = 0; index < count; ++index)
                {
                    const std::byte* record = mesh->vertex_bytes.data() + index * mesh->vertex_stride;
                    const math::vec3 position = read_vec3(record);
                    const math::vec4 placed_position =
                        source.world * math::vec4{position.x, position.y, position.z, 1.0f};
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
                    math::vec2 uv{0.0f, 0.0f};
                    if (uv_at)
                    {
                        float values[2];
                        std::memcpy(values, record + *uv_at, sizeof(values));
                        uv = math::vec2{values[0], values[1]};
                    }
                    merged.vertices.push_back(
                        {.pos = math::vec3{placed_position.x, placed_position.y, placed_position.z},
                         .uv = uv,
                         .normal = normal,
                         .tangent = math::vec4{1.0f, 0.0f, 0.0f, 1.0f}});
                }
                // Only the full level: a mesh's coarser levels follow its full index range.
                const std::size_t full = mesh->indices.empty() ? count
                                                               : (mesh->lods.empty() ? mesh->indices.size()
                                                                                     : mesh->lods.front().index_count);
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
                    merged.indices.insert(merged.indices.end(), {base + a, base + b, base + c});
                    merged.triangle_source.push_back(static_cast<std::uint32_t>(which));
                    ++merged.source_triangles[which];
                }
            }
            return merged;
        }

        // The mean of the sources' colours, @p color_of each, weighted by the triangles each gave.
        math::vec4 mean_source_color(const merged_meshes& merged,
                                     const std::function<math::vec4(const hlod_mesh&)>& color_of)
        {
            math::vec4 sum{0.0f, 0.0f, 0.0f, 0.0f};
            for (std::size_t which = 0; which < merged.sources.size(); ++which)
            {
                if (merged.source_triangles[which] == 0)
                {
                    continue;
                }
                const math::vec4 color =
                    color_of(merged.sources[which]) * static_cast<float>(merged.source_triangles[which]);
                sum = math::vec4{sum.x + color.x, sum.y + color.y, sum.z + color.z, sum.w + color.w};
            }
            const std::size_t triangles = merged.indices.size() / 3;
            const auto weight = static_cast<float>(triangles);
            return math::vec4{sum.x / weight, sum.y / weight, sum.z / weight, sum.w / weight};
        }

        // The merged meshes simplified as @p options ask: the records the simplified triangles use, in the order
        // they are first used, and those triangles.
        std::pair<std::vector<vertex_position_uv_normal_tangent>, std::vector<std::uint32_t>>
        simplify(const merged_meshes& merged, const hlod_options& options)
        {
            const std::vector<vertex_position_uv_normal_tangent>& vertices = merged.vertices;
            const std::vector<std::uint32_t>& indices = merged.indices;
            const std::size_t source_triangles = indices.size() / 3;
            // Meshes merged side by side keep their own borders, which the regular simplifier may refuse to
            // collapse far enough, so the sloppy one, which ignores the topology, is tried when it stalls and
            // taken only when it does better.
            const float reduction =
                std::clamp(std::isfinite(options.reduction) ? options.reduction : 1.0f, 1e-6f, 1.0f);
            const float* positions = &vertices.front().pos.x;
            const std::size_t stride = sizeof(vertex_position_uv_normal_tangent);
            const std::size_t by_share = static_cast<std::size_t>(static_cast<double>(source_triangles) * reduction);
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
            std::vector<vertex_position_uv_normal_tangent> compact(vertices.size());
            const std::size_t used = meshopt_optimizeVertexFetch(
                compact.data(), simplified.data(), simplified.size(), vertices.data(), vertices.size(), stride);
            compact.resize(used);
            return {std::move(compact), std::move(simplified)};
        }

        // sRGB-encoded @p value as linear, and back.
        float to_linear(std::uint8_t value)
        {
            const float c = static_cast<float>(value) / 255.0f;
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }

        std::uint8_t to_srgb_byte(float linear)
        {
            const float c = std::clamp(linear, 0.0f, 1.0f);
            const float encoded = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
            return static_cast<std::uint8_t>(std::lround(encoded * 255.0f));
        }

        std::uint8_t to_unorm_byte(float value)
        {
            return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        }

        // @p texture at @p uv, bilinearly, wrapping: each channel in [0, 1], the colour ones made linear first
        // when @p srgb.
        math::vec4 sample(const image& texture, math::vec2 uv, bool srgb)
        {
            const std::uint32_t width = texture.get_width();
            const std::uint32_t height = texture.get_height();
            if (width == 0 || height == 0 || !std::isfinite(uv.x) || !std::isfinite(uv.y))
            {
                return math::vec4{1.0f, 1.0f, 1.0f, 1.0f};
            }
            const float x = (uv.x - std::floor(uv.x)) * static_cast<float>(width) - 0.5f;
            const float y = (uv.y - std::floor(uv.y)) * static_cast<float>(height) - 0.5f;
            const float fx = std::floor(x);
            const float fy = std::floor(y);
            const float tx = x - fx;
            const float ty = y - fy;
            const auto wrap = [](float at, std::uint32_t size)
            {
                const auto whole = static_cast<std::int64_t>(at);
                const auto n = static_cast<std::int64_t>(size);
                return static_cast<std::uint32_t>(((whole % n) + n) % n);
            };
            const auto texel = [&](float px, float py)
            {
                const color c = texture.get_pixel(wrap(px, width), wrap(py, height));
                const auto channel = [srgb](std::uint8_t v)
                { return srgb ? to_linear(v) : static_cast<float>(v) / 255.0f; };
                return math::vec4{channel(c.r), channel(c.g), channel(c.b), static_cast<float>(c.a) / 255.0f};
            };
            const math::vec4 top = texel(fx, fy) * (1.0f - tx) + texel(fx + 1.0f, fy) * tx;
            const math::vec4 bottom = texel(fx, fy + 1.0f) * (1.0f - tx) + texel(fx + 1.0f, fy + 1.0f) * tx;
            return top * (1.0f - ty) + bottom * ty;
        }

        // The barycentric weights of @p p against the triangle @p a, @p b, @p c (any dimension through dot).
        math::vec3 barycentric(const math::vec3& p, const math::vec3& a, const math::vec3& b, const math::vec3& c)
        {
            const math::vec3 v0 = b - a;
            const math::vec3 v1 = c - a;
            const math::vec3 v2 = p - a;
            const float d00 = math::dot(v0, v0);
            const float d01 = math::dot(v0, v1);
            const float d11 = math::dot(v1, v1);
            const float d20 = math::dot(v2, v0);
            const float d21 = math::dot(v2, v1);
            const float denominator = d00 * d11 - d01 * d01;
            if (!(std::abs(denominator) > 0.0f))
            {
                return math::vec3{1.0f, 0.0f, 0.0f};
            }
            const float v = (d11 * d20 - d01 * d21) / denominator;
            const float w = (d00 * d21 - d01 * d20) / denominator;
            return math::vec3{1.0f - v - w, v, w};
        }

        math::vec3 normalized_or(const math::vec3& value, const math::vec3& fallback)
        {
            const float length = math::length(value);
            return length > 1e-12f ? value / length : fallback;
        }

        // Gives @p mesh texture coordinates from an unwrap and tangents from them; false when it cannot be unwrapped.
        bool unwrap(mesh_data& mesh, const hlod_bake_options& bake)
        {
            if (!generate_lightmap_uvs(mesh, lightmap_uv_options{.resolution = bake.size, .padding = bake.padding}) ||
                mesh.lightmap_uvs.size() * mesh.vertex_stride != mesh.vertex_bytes.size())
            {
                return false;
            }
            const std::size_t count = mesh.lightmap_uvs.size();
            std::vector<vertex_position_uv_normal> records(count);
            for (std::size_t index = 0; index < count; ++index)
            {
                vertex_position_uv_normal_tangent record;
                std::memcpy(&record, mesh.vertex_bytes.data() + index * mesh.vertex_stride, sizeof(record));
                records[index] = {.pos = record.pos, .uv = mesh.lightmap_uvs[index], .normal = record.normal};
            }
            std::vector<std::uint32_t> indices = mesh.indices;
            const std::vector<vertex_position_uv_normal_tangent> tangents = generate_tangents(records, indices);
            mesh = mesh_data::from_vertices(tangents, std::move(indices));
            mesh.bounds = mesh.compute_bounds();
            return true;
        }

        // Bakes the merged sources' surfaces into @p hlod's textures, laid out by its texture coordinates.
        hlod_textures bake_textures(const mesh_data& hlod,
                                    const merged_meshes& merged,
                                    const hlod_texture_loader& load_texture,
                                    const hlod_bake_options& bake,
                                    const math::vec4& mean_color)
        {
            const std::uint32_t size = std::max<std::uint32_t>(bake.size, 1);
            std::vector<bvh_triangle> triangles(merged.indices.size() / 3);
            for (std::size_t t = 0; t < triangles.size(); ++t)
            {
                triangles[t] = {merged.vertices[merged.indices[t * 3]].pos,
                                merged.vertices[merged.indices[t * 3 + 1]].pos,
                                merged.vertices[merged.indices[t * 3 + 2]].pos};
            }
            const bvh tree = build_bvh(triangles);
            const float reach = hlod.bounds ? std::max(math::length(hlod.bounds->max - hlod.bounds->min), 1.0f) : 1.0f;

            // Each source's maps, loaded once.
            std::vector<const image*> albedo(merged.sources.size(), nullptr);
            std::vector<const image*> orm(merged.sources.size(), nullptr);
            for (std::size_t which = 0; which < merged.sources.size(); ++which)
            {
                const hlod_mesh& source = merged.sources[which];
                if (load_texture && !source.albedo_map.empty())
                {
                    albedo[which] = load_texture(source.albedo_map, source.albedo_guid);
                }
                if (load_texture && !source.orm_map.empty())
                {
                    orm[which] = load_texture(source.orm_map, source.orm_guid);
                }
            }

            const std::size_t texels = static_cast<std::size_t>(size) * size;
            std::vector<math::vec4> base(texels);
            std::vector<math::vec3> normal(texels);
            std::vector<math::vec2> rough_metal(texels);
            std::vector<bool> filled(texels, false);

            const std::size_t count = hlod.vertex_bytes.size() / hlod.vertex_stride;
            std::vector<vertex_position_uv_normal_tangent> records(count);
            std::memcpy(records.data(), hlod.vertex_bytes.data(), count * sizeof(vertex_position_uv_normal_tangent));
            for (std::size_t t = 0; t + 2 < hlod.indices.size(); t += 3)
            {
                const vertex_position_uv_normal_tangent& a = records[hlod.indices[t]];
                const vertex_position_uv_normal_tangent& b = records[hlod.indices[t + 1]];
                const vertex_position_uv_normal_tangent& c = records[hlod.indices[t + 2]];
                const float scale = static_cast<float>(size);
                const math::vec3 ua{a.uv.x * scale, a.uv.y * scale, 0.0f};
                const math::vec3 ub{b.uv.x * scale, b.uv.y * scale, 0.0f};
                const math::vec3 uc{c.uv.x * scale, c.uv.y * scale, 0.0f};
                const auto lo = [size](float v)
                { return static_cast<std::uint32_t>(std::clamp(std::floor(v), 0.0f, static_cast<float>(size - 1))); };
                const std::uint32_t x0 = lo(std::min({ua.x, ub.x, uc.x}));
                const std::uint32_t x1 = lo(std::max({ua.x, ub.x, uc.x}));
                const std::uint32_t y0 = lo(std::min({ua.y, ub.y, uc.y}));
                const std::uint32_t y1 = lo(std::max({ua.y, ub.y, uc.y}));
                for (std::uint32_t y = y0; y <= y1; ++y)
                {
                    for (std::uint32_t x = x0; x <= x1; ++x)
                    {
                        const std::size_t at = static_cast<std::size_t>(y) * size + x;
                        if (filled[at])
                        {
                            continue;
                        }
                        const math::vec3 centre{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, 0.0f};
                        const math::vec3 w = barycentric(centre, ua, ub, uc);
                        constexpr float inside = -1e-4f;
                        if (w.x < inside || w.y < inside || w.z < inside)
                        {
                            continue;
                        }
                        const math::vec3 point = a.pos * w.x + b.pos * w.y + c.pos * w.z;
                        const math::vec3 n = normalized_or(a.normal * w.x + b.normal * w.y + c.normal * w.z,
                                                           math::vec3{0.0f, 0.0f, 1.0f});
                        const math::vec4 tw = a.tangent * w.x + b.tangent * w.y + c.tangent * w.z;
                        math::vec3 tangent = math::vec3{tw.x, tw.y, tw.z};
                        tangent = normalized_or(tangent - n * math::dot(n, tangent), math::vec3{1.0f, 0.0f, 0.0f});
                        const math::vec3 bitangent = math::cross(n, tangent) * (a.tangent.w < 0.0f ? -1.0f : 1.0f);

                        const std::optional<bvh_nearest> nearest = nearest_bvh(tree, triangles, point, reach);
                        if (!nearest)
                        {
                            continue;
                        }
                        const std::uint32_t source_triangle = nearest->triangle;
                        const vertex_position_uv_normal_tangent& sa =
                            merged.vertices[merged.indices[source_triangle * 3]];
                        const vertex_position_uv_normal_tangent& sb =
                            merged.vertices[merged.indices[source_triangle * 3 + 1]];
                        const vertex_position_uv_normal_tangent& sc =
                            merged.vertices[merged.indices[source_triangle * 3 + 2]];
                        const math::vec3 sw = barycentric(nearest->point, sa.pos, sb.pos, sc.pos);
                        const math::vec2 source_uv = sa.uv * sw.x + sb.uv * sw.y + sc.uv * sw.z;
                        const math::vec3 source_normal =
                            normalized_or(sa.normal * sw.x + sb.normal * sw.y + sc.normal * sw.z, n);
                        const std::uint32_t which = merged.triangle_source[source_triangle];
                        const hlod_mesh& source = merged.sources[which];

                        math::vec4 color = source.base_color;
                        if (albedo[which] != nullptr)
                        {
                            const math::vec4 texel = sample(*albedo[which], source_uv, true);
                            color =
                                math::vec4{color.x * texel.x, color.y * texel.y, color.z * texel.z, color.w * texel.w};
                        }
                        math::vec2 rm{source.roughness, source.metalness};
                        if (orm[which] != nullptr)
                        {
                            const math::vec4 texel = sample(*orm[which], source_uv, false);
                            rm = math::vec2{rm.x * texel.y, rm.y * texel.z};
                        }
                        base[at] = color;
                        normal[at] = normalized_or(math::vec3{math::dot(source_normal, tangent),
                                                              math::dot(source_normal, bitangent),
                                                              math::dot(source_normal, n)},
                                                   math::vec3{0.0f, 0.0f, 1.0f});
                        rough_metal[at] = rm;
                        filled[at] = true;
                    }
                }
            }

            // The padding: each unbaked texel next to a baked one takes the first baked neighbour's values, ring
            // by ring, so filtering at a chart's edge reaches baked texels alone.
            for (std::uint32_t pass = 0; pass < bake.padding + 1; ++pass)
            {
                std::vector<bool> next = filled;
                for (std::uint32_t y = 0; y < size; ++y)
                {
                    for (std::uint32_t x = 0; x < size; ++x)
                    {
                        const std::size_t at = static_cast<std::size_t>(y) * size + x;
                        if (filled[at])
                        {
                            continue;
                        }
                        constexpr int k_offsets[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                        for (const auto& offset : k_offsets)
                        {
                            const auto nx = static_cast<std::int64_t>(x) + offset[0];
                            const auto ny = static_cast<std::int64_t>(y) + offset[1];
                            if (nx < 0 || ny < 0 || nx >= size || ny >= size)
                            {
                                continue;
                            }
                            const std::size_t from = static_cast<std::size_t>(ny) * size + static_cast<std::size_t>(nx);
                            if (filled[from])
                            {
                                base[at] = base[from];
                                normal[at] = normal[from];
                                rough_metal[at] = rough_metal[from];
                                next[at] = true;
                                break;
                            }
                        }
                    }
                }
                filled = std::move(next);
            }

            hlod_textures out{image{size, size, color{0, 0, 0, 255}},
                              image{size, size, color{128, 128, 255, 255}},
                              image{size, size, color{255, 255, 0, 255}}};
            for (std::uint32_t y = 0; y < size; ++y)
            {
                for (std::uint32_t x = 0; x < size; ++x)
                {
                    const std::size_t at = static_cast<std::size_t>(y) * size + x;
                    const math::vec4 c = filled[at] ? base[at] : mean_color;
                    out.base_color.set_pixel(x, y, color{to_srgb_byte(c.x), to_srgb_byte(c.y), to_srgb_byte(c.z), 255});
                    if (filled[at])
                    {
                        const math::vec3 n = normal[at];
                        out.normal.set_pixel(x,
                                             y,
                                             color{to_unorm_byte(n.x * 0.5f + 0.5f),
                                                   to_unorm_byte(n.y * 0.5f + 0.5f),
                                                   to_unorm_byte(n.z * 0.5f + 0.5f),
                                                   255});
                        out.orm.set_pixel(
                            x, y, color{255, to_unorm_byte(rough_metal[at].x), to_unorm_byte(rough_metal[at].y), 255});
                    }
                }
            }
            return out;
        }
    } // namespace

    std::optional<cell_hlod> build_cell_hlod(std::string_view scene_text,
                                             const hlod_mesh_loader& load_mesh,
                                             const hlod_color_loader& load_color,
                                             const hlod_options& options,
                                             std::string* error)
    {
        const std::optional<merged_meshes> merged = merge_meshes(scene_text, load_mesh, error);
        if (!merged || merged->indices.empty())
        {
            return std::nullopt;
        }
        cell_hlod hlod;
        hlod.source_triangles = merged->indices.size() / 3;
        hlod.base_color = mean_source_color(
            *merged,
            [&load_color](const hlod_mesh& source)
            {
                math::vec4 color = source.base_color;
                if (!source.albedo_map.empty() && load_color)
                {
                    if (const std::optional<math::vec4> mean = load_color(source.albedo_map, source.albedo_guid))
                    {
                        color = math::vec4{color.x * mean->x, color.y * mean->y, color.z * mean->z, color.w * mean->w};
                    }
                }
                return color;
            });
        auto [vertices, indices] = simplify(*merged, options);
        hlod.mesh = mesh_data::from_vertices(vertices, std::move(indices));
        hlod.mesh.bounds = hlod.mesh.compute_bounds();
        return hlod;
    }

    std::optional<cell_hlod> build_textured_cell_hlod(std::string_view scene_text,
                                                      const hlod_mesh_loader& load_mesh,
                                                      const hlod_texture_loader& load_texture,
                                                      const hlod_options& options,
                                                      const hlod_bake_options& bake,
                                                      std::string* error)
    {
        const std::optional<merged_meshes> merged = merge_meshes(scene_text, load_mesh, error);
        if (!merged || merged->indices.empty())
        {
            return std::nullopt;
        }
        cell_hlod hlod;
        hlod.source_triangles = merged->indices.size() / 3;
        // The mean colour, each albedo map's mean texel in linear terms.
        std::unordered_map<const image*, math::vec4> means;
        hlod.base_color = mean_source_color(
            *merged,
            [&](const hlod_mesh& source)
            {
                math::vec4 color = source.base_color;
                const image* map = !source.albedo_map.empty() && load_texture
                                       ? load_texture(source.albedo_map, source.albedo_guid)
                                       : nullptr;
                if (map == nullptr)
                {
                    return color;
                }
                auto [entry, made] = means.try_emplace(map);
                if (made)
                {
                    const std::size_t n = static_cast<std::size_t>(map->get_width()) * map->get_height();
                    double sum[4] = {0.0, 0.0, 0.0, 0.0};
                    for (std::size_t index = 0; index < n; ++index)
                    {
                        const assets::color& texel = map->get_pixels()[index];
                        sum[0] += to_linear(texel.r);
                        sum[1] += to_linear(texel.g);
                        sum[2] += to_linear(texel.b);
                        sum[3] += texel.a / 255.0;
                    }
                    const double count = std::max<double>(static_cast<double>(n), 1.0);
                    entry->second = math::vec4{static_cast<float>(sum[0] / count),
                                               static_cast<float>(sum[1] / count),
                                               static_cast<float>(sum[2] / count),
                                               static_cast<float>(sum[3] / count)};
                }
                const math::vec4& mean = entry->second;
                return math::vec4{color.x * mean.x, color.y * mean.y, color.z * mean.z, color.w * mean.w};
            });
        auto [vertices, indices] = simplify(*merged, options);
        hlod.mesh = mesh_data::from_vertices(vertices, std::move(indices));
        hlod.mesh.bounds = hlod.mesh.compute_bounds();
        mesh_data unwrapped = hlod.mesh;
        if (unwrap(unwrapped, bake))
        {
            hlod.mesh = std::move(unwrapped);
            hlod.textures = bake_textures(hlod.mesh, *merged, load_texture, bake, hlod.base_color);
        }
        return hlod;
    }
} // namespace assets
