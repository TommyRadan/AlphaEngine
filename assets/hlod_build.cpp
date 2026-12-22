// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/hlod_build.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <assets/bvh.hpp>
#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/tangent.hpp>
#include <assets/terrain.hpp>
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

        // Reads the colour, roughness, metalness and albedo and ORM maps of the material description @p material
        // into @p out; whether it is opaque.
        bool read_material(const json* material, hlod_mesh& out)
        {
            if (material == nullptr || !material->is_object())
            {
                return true;
            }
            const json& fields = fields_of(*material);
            const auto transparent = fields.find("transparent");
            const bool opaque = transparent == fields.end() || !transparent->is_boolean() || !transparent->get<bool>();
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
            return opaque;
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

    std::string_view to_string(hlod_inclusion inclusion) noexcept
    {
        switch (inclusion)
        {
        case hlod_inclusion::automatic:
            return "auto";
        case hlod_inclusion::include:
            return "include";
        case hlod_inclusion::exclude:
            return "exclude";
        }
        return {};
    }

    std::optional<hlod_inclusion> parse_hlod_inclusion(std::string_view name) noexcept
    {
        for (const hlod_inclusion inclusion :
             {hlod_inclusion::automatic, hlod_inclusion::include, hlod_inclusion::exclude})
        {
            if (to_string(inclusion) == name)
            {
                return inclusion;
            }
        }
        return std::nullopt;
    }

    namespace
    {
        // A node's world matrix and whether it is drawn still: active, as its parents are, and moved by nothing of
        // its own or of a parent's.
        struct placed
        {
            math::mat4 world;
            bool active;
            bool still;
        };

        // The scene document in @p text, of a version this reads, or the reason it is not one.
        std::optional<json> read_scene_document(std::string_view text, std::string& reason)
        {
            json document = json::parse(text, nullptr, false);
            if (document.is_discarded() || !document.is_object())
            {
                reason = "not a JSON object";
                return std::nullopt;
            }
            const auto version = document.find("version");
            if (version == document.end() || !version->is_number_integer() ||
                version->get<std::int64_t>() < k_oldest_scene_version || version->get<std::int64_t>() > k_scene_version)
            {
                reason =
                    "not a scene file of a version this build reads (1 to " + std::to_string(k_scene_version) + ")";
                return std::nullopt;
            }
            const auto nodes = document.find("nodes");
            if (nodes == document.end() || !nodes->is_array())
            {
                reason = "the scene has no nodes";
                return std::nullopt;
            }
            return document;
        }

        // The numbers of the field @p name of @p fields into @p out, when it holds @p N numbers.
        template<std::size_t N>
        void read_numbers(const json& fields, const char* name, float (&out)[N])
        {
            if (const auto value = fields.find(name); value != fields.end())
            {
                if (const auto v = numbers(*value, N))
                {
                    for (std::size_t index = 0; index < N; ++index)
                    {
                        out[index] = (*v)[index];
                    }
                }
            }
        }

        float read_number(const json& fields, const char* name, float fallback)
        {
            const auto value = fields.find(name);
            return value != fields.end() && value->is_number() ? value->get<float>() : fallback;
        }

        // The terrain a "terrain" component describes, placed by @p world; none without a heightmap.
        std::optional<hlod_terrain> read_terrain(const json& component, const math::mat4& world)
        {
            const json& fields = fields_of(component);
            hlod_terrain terrain;
            terrain.world = world;
            if (const auto map = fields.find("heightmap"); map != fields.end())
            {
                terrain.heightmap = reference_path(*map);
                terrain.heightmap_guid = reference_guid(*map);
            }
            if (terrain.heightmap.empty())
            {
                return std::nullopt;
            }
            if (const auto map = fields.find("splat_map"); map != fields.end())
            {
                terrain.splat_map = reference_path(*map);
                terrain.splat_guid = reference_guid(*map);
            }
            terrain.size = read_number(fields, "size", terrain.size);
            terrain.height_scale = read_number(fields, "height_scale", terrain.height_scale);
            if (const auto apron = fields.find("apron"); apron != fields.end() && apron->is_boolean())
            {
                terrain.apron = apron->get<bool>();
            }
            terrain.joined_edges =
                static_cast<std::uint8_t>(std::clamp(read_number(fields, "joined_edges", 0.0f), 0.0f, 15.0f));
            terrain.source_size = read_number(fields, "source_size", 0.0f);
            float offset[2] = {0.0f, 0.0f};
            read_numbers(fields, "source_offset", offset);
            terrain.source_offset = math::vec2{offset[0], offset[1]};
            for (std::size_t layer = 0; layer < 4; ++layer)
            {
                const std::string prefix = "layer" + std::to_string(layer);
                if (const auto map = fields.find(prefix + "_albedo"); map != fields.end())
                {
                    terrain.layer_albedo[layer] = reference_path(*map);
                    terrain.layer_albedo_guid[layer] = reference_guid(*map);
                }
                float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                read_numbers(fields, (prefix + "_color").c_str(), color);
                terrain.layer_color[layer] = math::vec4{color[0], color[1], color[2], color[3]};
            }
            float scale[4] = {8.0f, 8.0f, 8.0f, 8.0f};
            read_numbers(fields, "layer_scale", scale);
            terrain.layer_scale = math::vec4{scale[0], scale[1], scale[2], scale[3]};
            float roughness[4] = {0.9f, 0.9f, 0.9f, 0.9f};
            read_numbers(fields, "layer_roughness", roughness);
            terrain.layer_roughness = math::vec4{roughness[0], roughness[1], roughness[2], roughness[3]};
            return terrain;
        }

        // The foliage layer a "foliage" component describes, placed by @p world; none without stored plants.
        std::optional<hlod_foliage> read_foliage(const json& component, const math::mat4& world)
        {
            const json& fields = fields_of(component);
            hlod_foliage foliage;
            foliage.world = world;
            if (const auto layer = fields.find("layer"); layer != fields.end())
            {
                foliage.layer = reference_path(*layer);
                foliage.layer_guid = reference_guid(*layer);
            }
            if (const auto instances = fields.find("instances"); instances != fields.end())
            {
                foliage.instances = reference_path(*instances);
                foliage.instances_guid = reference_guid(*instances);
            }
            if (foliage.layer.empty() || foliage.instances.empty())
            {
                return std::nullopt;
            }
            return foliage;
        }

        // Applies a prefab entry's overrides (runtime/scene_serializer.hpp) to the prefab's kept nodes @p nodes, as
        // the runtime does before it builds them: a node's active flag, its transform's parts and its components'
        // fields. What this cannot place is left alone, as the runtime warns and skips it.
        void apply_overrides(json& nodes, const json& overrides)
        {
            if (!overrides.is_array())
            {
                return;
            }
            for (const json& item : overrides)
            {
                const auto path = item.is_object() ? item.find("node") : item.end();
                const auto property = item.is_object() ? item.find("property") : item.end();
                const auto value = item.is_object() ? item.find("value") : item.end();
                if (path == item.end() || !path->is_array() || path->size() != 1 || !(*path)[0].is_number_integer() ||
                    property == item.end() || !property->is_string() || value == item.end())
                {
                    continue;
                }
                const std::int64_t id = (*path)[0].get<std::int64_t>();
                const auto target = std::find_if(nodes.begin(),
                                                 nodes.end(),
                                                 [id](const json& node)
                                                 {
                                                     const auto own = node.find("id");
                                                     return own != node.end() && own->is_number_integer() &&
                                                            own->get<std::int64_t>() == id;
                                                 });
                if (target == nodes.end())
                {
                    continue;
                }
                const std::string name = property->get<std::string>();
                if (name == "active")
                {
                    (*target)["active"] = *value;
                    continue;
                }
                constexpr std::string_view transform_prefix = "transform.";
                if (name.starts_with(transform_prefix))
                {
                    (*target)["transform"][name.substr(transform_prefix.size())] = *value;
                    continue;
                }
                const std::size_t dot = name.find('.');
                if (dot == std::string::npos)
                {
                    continue;
                }
                const std::string type = name.substr(0, dot);
                auto components = target->find("components");
                if (components == target->end() || !components->is_array())
                {
                    continue;
                }
                for (json& component : *components)
                {
                    if (component.is_object() && component.value("type", std::string{}) == type)
                    {
                        component["fields"][name.substr(dot + 1)] = *value;
                        break;
                    }
                }
            }
        }

        // Walks @p nodes, in file order, into @p out. A node whose parent is not among @p nodes hangs under
        // @p root_parent (a prefab's root, under the entry's parent), or is a root without it. A prefab entry is
        // read through @p load_file, unless @p in_prefab (a prefab inside a prefab, which the runtime skips).
        void collect_nodes(const json& nodes,
                           const std::optional<placed>& root_parent,
                           const hlod_file_loader& load_file,
                           bool in_prefab,
                           hlod_inputs& out)
        {
            // The format lists every parent before its children, so one pass in file order finds each parent
            // placed; a parent listed later, or missing, leaves the node under root_parent.
            std::unordered_map<std::int64_t, placed> by_id;
            for (const json& node : nodes)
            {
                if (!node.is_object())
                {
                    continue;
                }
                const auto active = node.find("active");
                placed self{local_matrix(node),
                            active == node.end() || !active->is_boolean() || active->get<bool>(),
                            !moves(node)};
                std::optional<placed> up = root_parent;
                if (const auto parent = node.find("parent"); parent != node.end() && parent->is_number_integer())
                {
                    if (const auto found = by_id.find(parent->get<std::int64_t>()); found != by_id.end())
                    {
                        up = found->second;
                    }
                }
                if (up)
                {
                    self.world = up->world * self.world;
                    self.active = self.active && up->active;
                    self.still = self.still && up->still;
                }
                if (const auto id = node.find("id"); id != node.end() && id->is_number_integer())
                {
                    by_id[id->get<std::int64_t>()] = self;
                }

                if (const auto prefab = node.find("prefab"); prefab != node.end())
                {
                    if (in_prefab || !load_file || !self.active)
                    {
                        continue;
                    }
                    const std::vector<std::byte>* bytes = load_file(reference_path(*prefab), reference_guid(*prefab));
                    std::string reason;
                    const std::optional<json> document =
                        bytes == nullptr
                            ? std::nullopt
                            : read_scene_document(
                                  std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()},
                                  reason);
                    if (!document)
                    {
                        continue;
                    }
                    // The prefab's root, the first top-level node, and its subtree, as the runtime keeps them.
                    json kept = json::array();
                    std::unordered_map<std::int64_t, bool> in_subtree;
                    for (const json& prefab_node : (*document)["nodes"])
                    {
                        if (!prefab_node.is_object())
                        {
                            continue;
                        }
                        const auto parent = prefab_node.find("parent");
                        const bool top = parent == prefab_node.end() || parent->is_null();
                        const bool under =
                            !top && parent->is_number_integer() && in_subtree.contains(parent->get<std::int64_t>());
                        if ((top && kept.empty()) || under)
                        {
                            kept.push_back(prefab_node);
                            if (const auto id = prefab_node.find("id");
                                id != prefab_node.end() && id->is_number_integer())
                            {
                                in_subtree[id->get<std::int64_t>()] = true;
                            }
                        }
                    }
                    if (kept.empty())
                    {
                        continue;
                    }
                    if (const auto overrides = node.find("overrides"); overrides != node.end())
                    {
                        apply_overrides(kept, *overrides);
                    }
                    // The entry's name, active flag and transform stand for the root's; a transform the entry does
                    // not give is the identity.
                    json& root = kept[0];
                    root.erase("transform");
                    for (const char* key : {"name", "active", "transform"})
                    {
                        if (const auto own = node.find(key); own != node.end())
                        {
                            root[key] = *own;
                        }
                    }
                    root["parent"] = nullptr;
                    collect_nodes(kept, up, load_file, true, out);
                    continue;
                }
                if (!self.active)
                {
                    continue;
                }
                if (const json* component = component_of(node, "mesh"))
                {
                    const json& fields = fields_of(*component);
                    hlod_inclusion inclusion = hlod_inclusion::automatic;
                    if (const auto field = fields.find("hlod"); field != fields.end() && field->is_string())
                    {
                        inclusion = parse_hlod_inclusion(field->get<std::string>()).value_or(hlod_inclusion::automatic);
                    }
                    hlod_mesh mesh;
                    if (const auto reference = fields.find("mesh"); reference != fields.end())
                    {
                        mesh.reference = reference_path(*reference);
                        mesh.guid = reference_guid(*reference);
                    }
                    mesh.world = self.world;
                    const auto material = fields.find("material");
                    const bool opaque = read_material(material != fields.end() ? &*material : nullptr, mesh);
                    const bool taken = inclusion == hlod_inclusion::include ||
                                       (inclusion == hlod_inclusion::automatic && self.still && opaque);
                    if (taken && !mesh.reference.empty())
                    {
                        out.meshes.push_back(std::move(mesh));
                    }
                }
                if (!self.still)
                {
                    continue;
                }
                if (const json* component = component_of(node, "terrain"))
                {
                    if (std::optional<hlod_terrain> terrain = read_terrain(*component, self.world))
                    {
                        out.terrains.push_back(std::move(*terrain));
                    }
                }
                if (const json* component = component_of(node, "foliage"))
                {
                    if (std::optional<hlod_foliage> foliage = read_foliage(*component, self.world))
                    {
                        out.foliage.push_back(std::move(*foliage));
                    }
                }
            }
        }
    } // namespace

    std::optional<hlod_inputs>
    collect_hlod_inputs(std::string_view scene_text, const hlod_file_loader& load_file, std::string* error)
    {
        std::string reason;
        const std::optional<json> document = read_scene_document(scene_text, reason);
        if (!document)
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return std::nullopt;
        }
        hlod_inputs inputs;
        collect_nodes((*document)["nodes"], std::nullopt, load_file, false, inputs);
        return inputs;
    }

    std::optional<std::vector<hlod_mesh>> collect_hlod_meshes(std::string_view scene_text, std::string* error)
    {
        std::optional<hlod_inputs> inputs = collect_hlod_inputs(scene_text, {}, error);
        if (!inputs)
        {
            return std::nullopt;
        }
        return std::move(inputs->meshes);
    }

    namespace
    {
        // The meshes of a cell merged in world space: their records (position, the source's own texture
        // coordinates and normal), their triangles and, per triangle, the source it came from.
        // What the bake samples on one source's surface: a mesh's or a foliage type's material, or a terrain's
        // layers blended by its splat map.
        struct source_material
        {
            math::vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
            float roughness{1.0f};
            float metalness{0.0f};
            const image* albedo{nullptr};
            const image* orm{nullptr};
            // The mesh it came from, for an HLOD of one colour from mean colours alone; null for the others.
            const hlod_mesh* mesh{nullptr};
            // A terrain's: its splat map (none: its first layer alone), its layers, and its size, which turns its
            // texture coordinates into metres.
            bool terrain{false};
            const image* splat{nullptr};
            std::array<const image*, 4> layers{};
            std::array<math::vec4, 4> layer_color{};
            math::vec4 layer_scale{8.0f, 8.0f, 8.0f, 8.0f};
            math::vec4 layer_roughness{0.9f, 0.9f, 0.9f, 0.9f};
            float size{1.0f};
            // Where its layers start in metres: a tile's place in its whole terrain.
            math::vec2 layer_origin{};
        };

        struct merged_meshes
        {
            std::vector<source_material> materials;
            std::vector<vertex_position_uv_normal_tangent> vertices;
            std::vector<std::uint32_t> indices;
            std::vector<std::uint32_t> triangle_source;
            // Per material, the triangles it gave.
            std::vector<std::size_t> source_triangles;
            // Per record, whether simplification keeps it where it is: a tile's vertices along an edge it shares
            // with a neighbouring tile, so the two tiles' HLODs meet. Shorter than the records when none past its
            // end is kept.
            std::vector<unsigned char> locked;
            // Per triangle, whether it is of a tile's terrain, which is simplified apart from the rest with its
            // locked records kept where they are. Shorter than the triangles when none past its end is.
            std::vector<bool> tiles;
            // Per record, the one that stands for it as the tiles are simplified (join_tiles); empty when each
            // stands for itself.
            std::vector<std::uint32_t> joined;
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

        // Adds @p mesh, placed by @p world, to @p merged as material @p material's: its full level, wound back
        // where @p world mirrors.
        void append(merged_meshes& merged, const mesh_data& mesh, const math::mat4& world, std::uint32_t material)
        {
            if (mesh.vertex_stride < sizeof(math::vec3) || mesh.vertex_bytes.empty())
            {
                return;
            }
            const std::size_t count = mesh.vertex_bytes.size() / mesh.vertex_stride;
            const std::optional<std::size_t> normal_at = normal_offset(mesh.format);
            const std::optional<std::size_t> uv_at = uv_offset(mesh.format);
            const math::mat4 normal_matrix = math::transpose(math::inverse(world));
            // A mirroring matrix turns each triangle's winding; the HLOD is drawn with no mirroring of its own, so
            // its triangles are wound back.
            const bool mirrored = determinant3(world) < 0.0f;
            const auto base = static_cast<std::uint32_t>(merged.vertices.size());
            for (std::size_t index = 0; index < count; ++index)
            {
                const std::byte* record = mesh.vertex_bytes.data() + index * mesh.vertex_stride;
                const math::vec3 position = read_vec3(record);
                const math::vec4 placed_position = world * math::vec4{position.x, position.y, position.z, 1.0f};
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
                merged.vertices.push_back({.pos = math::vec3{placed_position.x, placed_position.y, placed_position.z},
                                           .uv = uv,
                                           .normal = normal,
                                           .tangent = math::vec4{1.0f, 0.0f, 0.0f, 1.0f}});
            }
            // Only the full level: a mesh's coarser levels follow its full index range.
            const std::size_t full = mesh.indices.empty()
                                         ? count
                                         : (mesh.lods.empty() ? mesh.indices.size() : mesh.lods.front().index_count);
            for (std::size_t index = 0; index + 2 < full; index += 3)
            {
                std::uint32_t a = static_cast<std::uint32_t>(index);
                std::uint32_t b = static_cast<std::uint32_t>(index + 1);
                std::uint32_t c = static_cast<std::uint32_t>(index + 2);
                if (!mesh.indices.empty())
                {
                    a = mesh.indices[index];
                    b = mesh.indices[index + 1];
                    c = mesh.indices[index + 2];
                }
                if (mirrored)
                {
                    std::swap(b, c);
                }
                merged.indices.insert(merged.indices.end(), {base + a, base + b, base + c});
                merged.triangle_source.push_back(material);
                ++merged.source_triangles[material];
            }
        }

        // A new material of @p merged, its index.
        std::uint32_t add_material(merged_meshes& merged, const source_material& material)
        {
            merged.materials.push_back(material);
            merged.source_triangles.push_back(0);
            return static_cast<std::uint32_t>(merged.materials.size() - 1);
        }

        float to_linear(std::uint8_t value);

        // The mean linear colour of @p texture's texels, those under the alpha cutoff left out when @p cutout.
        math::vec4 mean_texel(const image& texture, bool cutout)
        {
            const std::size_t n = static_cast<std::size_t>(texture.get_width()) * texture.get_height();
            double sum[4] = {0.0, 0.0, 0.0, 0.0};
            std::size_t counted = 0;
            for (std::size_t index = 0; index < n; ++index)
            {
                const color& texel = texture.get_pixels()[index];
                if (cutout && texel.a < 128)
                {
                    continue;
                }
                sum[0] += to_linear(texel.r);
                sum[1] += to_linear(texel.g);
                sum[2] += to_linear(texel.b);
                sum[3] += texel.a / 255.0;
                ++counted;
            }
            if (counted == 0)
            {
                return math::vec4{1.0f, 1.0f, 1.0f, 1.0f};
            }
            const auto count = static_cast<double>(counted);
            return math::vec4{static_cast<float>(sum[0] / count),
                              static_cast<float>(sum[1] / count),
                              static_cast<float>(sum[2] / count),
                              static_cast<float>(sum[3] / count)};
        }

        math::vec4 times(const math::vec4& a, const math::vec4& b)
        {
            return math::vec4{a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w};
        }

        // Adds a terrain's heightfield, built into a grid of @p quads quads a side and placed by its node, as a
        // material of its layers; nothing when its heightmap cannot be read.
        void append_terrain(merged_meshes& merged,
                            const hlod_terrain& terrain,
                            const hlod_loaders& loaders,
                            std::uint32_t quads)
        {
            const std::vector<std::byte>* bytes =
                loaders.file ? loaders.file(terrain.heightmap, terrain.heightmap_guid) : nullptr;
            if (bytes == nullptr)
            {
                return;
            }
            std::string reason;
            std::optional<heightmap> heights = decode_heightmap(*bytes, terrain.heightmap, reason);
            // A tile's file carries its apron as a ring around its own samples.
            if (heights && terrain.apron)
            {
                heights = unpad_heightmap(*heights);
            }
            if (!heights || !heights->valid() || !(terrain.size > 0.0f))
            {
                return;
            }
            const terrain_heightfield field{.heights = &*heights,
                                            .size = terrain.size,
                                            .height_scale = terrain.height_scale,
                                            .joined_edges = terrain.joined_edges};
            const mesh_data grid = build_terrain_tile(field,
                                                      terrain_tile{.min_x = -terrain.size * 0.5f,
                                                                   .min_y = -terrain.size * 0.5f,
                                                                   .extent = terrain.size,
                                                                   .quads = std::max<std::uint32_t>(quads, 1)});
            source_material material;
            material.terrain = true;
            material.size = terrain.size;
            // A tile's layers start where its square lies in the whole terrain's texture space, in metres.
            if (terrain.source_size > 0.0f)
            {
                material.layer_origin = terrain.source_offset * terrain.source_size;
            }
            material.metalness = 0.0f;
            material.layer_color = terrain.layer_color;
            material.layer_scale = terrain.layer_scale;
            material.layer_roughness = terrain.layer_roughness;
            if (loaders.texture)
            {
                if (!terrain.splat_map.empty())
                {
                    material.splat = loaders.texture(terrain.splat_map, terrain.splat_guid);
                }
                for (std::size_t layer = 0; layer < 4; ++layer)
                {
                    if (!terrain.layer_albedo[layer].empty())
                    {
                        material.layers[layer] =
                            loaders.texture(terrain.layer_albedo[layer], terrain.layer_albedo_guid[layer]);
                    }
                }
            }
            const std::size_t first = merged.vertices.size();
            const std::size_t first_triangle = merged.triangle_source.size();
            append(merged, grid, terrain.world, add_material(merged, material));
            // A tile's records along an edge it shares, its skirt's among them, are kept where they are.
            if (terrain.joined_edges != 0u)
            {
                merged.tiles.resize(first_triangle, false);
                merged.tiles.resize(merged.triangle_source.size(), true);
                const float half = terrain.size * 0.5f;
                const float near = terrain.size * 1e-5f;
                merged.locked.resize(merged.vertices.size(), 0);
                const std::size_t count = grid.vertex_bytes.size() / grid.vertex_stride;
                for (std::size_t index = 0; index < count; ++index)
                {
                    const math::vec3 at = read_vec3(grid.vertex_bytes.data() + index * grid.vertex_stride);
                    const bool on_edge =
                        ((terrain.joined_edges & terrain_edge::west) != 0u && std::abs(at.x + half) <= near) ||
                        ((terrain.joined_edges & terrain_edge::east) != 0u && std::abs(at.x - half) <= near) ||
                        ((terrain.joined_edges & terrain_edge::south) != 0u && std::abs(at.y + half) <= near) ||
                        ((terrain.joined_edges & terrain_edge::north) != 0u && std::abs(at.y - half) <= near);
                    merged.locked[first + index] = on_edge ? 1 : 0;
                }
            }
        }

        // Two crossed upright cards @p width wide and @p height tall, their feet at the origin, facing both ways,
        // with texture coordinates across each.
        mesh_data foliage_cards(float width, float height)
        {
            std::vector<vertex_position_uv_normal> vertices;
            std::vector<std::uint32_t> indices;
            for (const math::vec3 across : {math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}})
            {
                const math::vec3 facing{-across.y, across.x, 0.0f};
                for (const float side : {1.0f, -1.0f})
                {
                    const auto base = static_cast<std::uint32_t>(vertices.size());
                    const math::vec3 normal = facing * side;
                    for (const auto& [u, v] :
                         {std::pair{0.0f, 0.0f}, std::pair{1.0f, 0.0f}, std::pair{1.0f, 1.0f}, std::pair{0.0f, 1.0f}})
                    {
                        const math::vec3 at = across * ((u - 0.5f) * width) + math::vec3{0.0f, 0.0f, v * height};
                        vertices.push_back({.pos = at, .uv = math::vec2{u, 1.0f - v}, .normal = normal});
                    }
                    // Counter-clockwise seen from the side the normal faces.
                    if (side > 0.0f)
                    {
                        indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
                    }
                    else
                    {
                        indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
                    }
                }
            }
            return mesh_data::from_vertices(vertices, std::move(indices));
        }

        // Adds a foliage layer's plants of the types at least @p min_height tall as crossed cards, placed by their
        // node, each type a material of its colour; nothing when its description or plants cannot be read.
        void append_foliage(merged_meshes& merged,
                            const hlod_foliage& foliage,
                            const hlod_loaders& loaders,
                            float min_height)
        {
            if (!loaders.file)
            {
                return;
            }
            const std::vector<std::byte>* description = loaders.file(foliage.layer, foliage.layer_guid);
            const std::vector<std::byte>* stored = loaders.file(foliage.instances, foliage.instances_guid);
            if (description == nullptr || stored == nullptr)
            {
                return;
            }
            std::string reason;
            const std::optional<foliage_layer> layer = parse_foliage_layer(
                std::string_view{reinterpret_cast<const char*>(description->data()), description->size()}, &reason);
            const std::optional<std::vector<foliage_instance>> plants = decode_foliage(*stored, reason);
            if (!layer || !plants)
            {
                return;
            }
            // Per type: its footprint and height at a scale of 1, and its material, made the first time a plant
            // of it goes in.
            struct type_cards
            {
                float width{0.0f};
                float height{0.0f};
                std::optional<std::uint32_t> material;
            };
            std::vector<type_cards> types(layer->types.size());
            for (std::size_t index = 0; index < layer->types.size(); ++index)
            {
                const foliage_layer_type& type = layer->types[index];
                types[index].height = type.height;
                types[index].width = type.height * 0.6f;
                const mesh_data* mesh =
                    type.levels.empty() || !loaders.mesh ? nullptr : loaders.mesh(type.levels.front().mesh, {});
                if (mesh != nullptr)
                {
                    if (const std::optional<math::aabb> bounds = mesh->bounds ? mesh->bounds : mesh->compute_bounds())
                    {
                        types[index].height = bounds->max.z - std::min(bounds->min.z, 0.0f);
                        types[index].width = std::max(bounds->max.x - bounds->min.x, bounds->max.y - bounds->min.y);
                    }
                }
            }
            std::unordered_map<std::uint64_t, mesh_data> cards;
            for (const foliage_instance& plant : *plants)
            {
                if (plant.type >= types.size())
                {
                    continue;
                }
                type_cards& type = types[plant.type];
                const float height = type.height * plant.scale;
                if (!(height >= min_height) || !(type.width > 0.0f))
                {
                    continue;
                }
                if (!type.material)
                {
                    const foliage_layer_type& source = layer->types[plant.type];
                    source_material material;
                    material.base_color = source.color;
                    material.roughness = source.roughness;
                    const std::string& albedo = source.levels.empty() || source.levels.front().albedo.empty()
                                                    ? source.albedo
                                                    : source.levels.front().albedo;
                    if (!albedo.empty() && loaders.texture)
                    {
                        if (const image* map = loaders.texture(albedo, {}))
                        {
                            material.base_color = times(material.base_color, mean_texel(*map, true));
                        }
                    }
                    type.material = add_material(merged, material);
                }
                const math::mat4 place = foliage.world * math::translate(plant.position) *
                                         math::rotate(plant.yaw, math::vec3{0.0f, 0.0f, 1.0f}) *
                                         math::scale(math::vec3{plant.scale, plant.scale, plant.scale});
                const std::uint64_t key = plant.type;
                auto [entry, made] = cards.try_emplace(key);
                if (made)
                {
                    entry->second = foliage_cards(type.width, type.height);
                }
                append(merged, entry->second, place, *type.material);
            }
        }

        // The meshes, terrains and foliage of @p inputs merged in world space.
        merged_meshes merge_inputs(const hlod_inputs& inputs, const hlod_loaders& loaders, const hlod_options& options)
        {
            merged_meshes merged;
            for (const hlod_mesh& source : inputs.meshes)
            {
                const mesh_data* mesh = loaders.mesh ? loaders.mesh(source.reference, source.guid) : nullptr;
                if (mesh == nullptr)
                {
                    continue;
                }
                source_material material;
                material.base_color = source.base_color;
                material.roughness = source.roughness;
                material.metalness = source.metalness;
                material.mesh = &source;
                if (loaders.texture && !source.albedo_map.empty())
                {
                    material.albedo = loaders.texture(source.albedo_map, source.albedo_guid);
                }
                if (loaders.texture && !source.orm_map.empty())
                {
                    material.orm = loaders.texture(source.orm_map, source.orm_guid);
                }
                append(merged, *mesh, source.world, add_material(merged, material));
            }
            for (const hlod_terrain& terrain : inputs.terrains)
            {
                append_terrain(merged, terrain, loaders, options.terrain_quads);
            }
            for (const hlod_foliage& foliage : inputs.foliage)
            {
                append_foliage(merged, foliage, loaders, options.min_foliage_height);
            }
            return merged;
        }

        // The mean linear colour of @p material's surface: its factor times its albedo map's mean, or a terrain's
        // layers weighted by its splat map's mean weights.
        math::vec4 material_mean(const source_material& material)
        {
            if (!material.terrain)
            {
                return material.albedo != nullptr ? times(material.base_color, mean_texel(*material.albedo, false))
                                                  : material.base_color;
            }
            math::vec4 weights{1.0f, 0.0f, 0.0f, 0.0f};
            if (material.splat != nullptr)
            {
                const std::size_t n =
                    static_cast<std::size_t>(material.splat->get_width()) * material.splat->get_height();
                double sum[4] = {0.0, 0.0, 0.0, 0.0};
                for (std::size_t index = 0; index < n; ++index)
                {
                    const color& texel = material.splat->get_pixels()[index];
                    sum[0] += texel.r;
                    sum[1] += texel.g;
                    sum[2] += texel.b;
                    sum[3] += texel.a;
                }
                const double total = sum[0] + sum[1] + sum[2] + sum[3];
                if (total > 0.0)
                {
                    weights = math::vec4{static_cast<float>(sum[0] / total),
                                         static_cast<float>(sum[1] / total),
                                         static_cast<float>(sum[2] / total),
                                         static_cast<float>(sum[3] / total)};
                }
            }
            math::vec4 mean{0.0f, 0.0f, 0.0f, 0.0f};
            const float w[4] = {weights.x, weights.y, weights.z, weights.w};
            for (std::size_t layer = 0; layer < 4; ++layer)
            {
                math::vec4 layer_color = material.layer_color[layer];
                if (material.layers[layer] != nullptr)
                {
                    layer_color = times(layer_color, mean_texel(*material.layers[layer], false));
                }
                mean = mean + layer_color * w[layer];
            }
            mean.w = 1.0f;
            return mean;
        }

        // The mean of the materials' colours, @p color_of each, weighted by the triangles each gave.
        math::vec4 mean_source_color(const merged_meshes& merged,
                                     const std::function<math::vec4(const source_material&)>& color_of)
        {
            math::vec4 sum{0.0f, 0.0f, 0.0f, 0.0f};
            for (std::size_t which = 0; which < merged.materials.size(); ++which)
            {
                if (merged.source_triangles[which] == 0)
                {
                    continue;
                }
                sum = sum + color_of(merged.materials[which]) * static_cast<float>(merged.source_triangles[which]);
            }
            const std::size_t triangles = merged.indices.size() / 3;
            const auto weight = static_cast<float>(triangles);
            return math::vec4{sum.x / weight, sum.y / weight, sum.z / weight, sum.w / weight};
        }

        // Joins the tiles of @p merged, the meshes of HLODs simplified already, into one ground for simplify: the
        // records at one position, which the texture charts of an HLOD split and which two HLODs that meet each
        // have, stand for one another, and those along the border of the ground are locked. Another HLOD can meet it
        // there; inside it no seam is left to open.
        void join_tiles(merged_meshes& merged)
        {
            const std::size_t triangles = std::min(merged.tiles.size(), merged.triangle_source.size());
            std::vector<std::uint32_t> corners;
            float reach = 1.0f;
            for (std::size_t triangle = 0; triangle < triangles; ++triangle)
            {
                if (!merged.tiles[triangle])
                {
                    continue;
                }
                for (std::size_t corner = triangle * 3; corner < triangle * 3 + 3; ++corner)
                {
                    corners.push_back(merged.indices[corner]);
                    const math::vec3& at = merged.vertices[merged.indices[corner]].pos;
                    reach = std::max({reach, std::abs(at.x), std::abs(at.y), std::abs(at.z)});
                }
            }
            if (corners.empty())
            {
                return;
            }

            // Two tiles place the vertices they share from their own centres, so they agree but for rounding, a few
            // units in the last place of the largest coordinate. Records are looked up by the cube they lie in, and
            // in those around it, each cube wider than that.
            const float near = reach * 1e-6f;
            using cube = std::array<std::int64_t, 3>;
            const auto hash = [](const cube& at)
            {
                std::uint64_t mixed = 0;
                for (const std::int64_t part : at)
                {
                    mixed = (mixed ^ static_cast<std::uint64_t>(part)) * 0x9E3779B97F4A7C15ull;
                    mixed ^= mixed >> 32;
                }
                return static_cast<std::size_t>(mixed);
            };
            std::unordered_map<cube, std::vector<std::uint32_t>, decltype(hash)> kept(corners.size(), hash);
            const auto standing_for = [&](std::uint32_t record)
            {
                const math::vec3& at = merged.vertices[record].pos;
                const auto part = [near](float value)
                { return static_cast<std::int64_t>(std::floor(static_cast<double>(value) / (2.0 * near))); };
                const cube own{part(at.x), part(at.y), part(at.z)};
                for (int neighbour = 0; neighbour < 27; ++neighbour)
                {
                    const cube around{
                        own[0] + neighbour % 3 - 1, own[1] + neighbour / 3 % 3 - 1, own[2] + neighbour / 9 - 1};
                    const auto found = kept.find(around);
                    if (found == kept.end())
                    {
                        continue;
                    }
                    for (const std::uint32_t other : found->second)
                    {
                        const math::vec3 apart = merged.vertices[other].pos - at;
                        if (std::abs(apart.x) <= near && std::abs(apart.y) <= near && std::abs(apart.z) <= near)
                        {
                            return other;
                        }
                    }
                }
                kept[own].push_back(record);
                return record;
            };
            merged.joined.resize(merged.vertices.size());
            for (std::size_t record = 0; record < merged.joined.size(); ++record)
            {
                merged.joined[record] = static_cast<std::uint32_t>(record);
            }
            std::vector<bool> placed(merged.vertices.size(), false);
            for (const std::uint32_t record : corners)
            {
                if (!placed[record])
                {
                    placed[record] = true;
                    merged.joined[record] = standing_for(record);
                }
            }

            // An edge that one triangle alone has, with none on its other side, is on the border.
            std::unordered_set<std::uint64_t> edges;
            const auto edge = [](std::uint32_t from, std::uint32_t to)
            { return (static_cast<std::uint64_t>(from) << 32) | to; };
            const auto each_edge = [&](const auto& visit)
            {
                for (std::size_t corner = 0; corner < corners.size(); ++corner)
                {
                    const std::size_t next = corner % 3 == 2 ? corner - 2 : corner + 1;
                    visit(merged.joined[corners[corner]], merged.joined[corners[next]]);
                }
            };
            each_edge([&](std::uint32_t from, std::uint32_t to) { edges.insert(edge(from, to)); });
            merged.locked.resize(merged.vertices.size(), 0);
            each_edge(
                [&](std::uint32_t from, std::uint32_t to)
                {
                    if (!edges.contains(edge(to, from)))
                    {
                        merged.locked[from] = 1;
                        merged.locked[to] = 1;
                    }
                });
        }

        // Meshes simplified into one: its records, its triangles and how many of those, the first ones, are of
        // tiles.
        struct simplified_meshes
        {
            std::vector<vertex_position_uv_normal_tangent> vertices;
            std::vector<std::uint32_t> indices;
            std::size_t tile_triangles{0};
        };

        // The merged meshes simplified as @p options ask: the records the simplified triangles use, in the order
        // they are first used, and those triangles, the tiles' first.
        simplified_meshes simplify(const merged_meshes& merged, const hlod_options& options)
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
            // Records that others stand for lie where those do without a triangle of the tiles' using them, which the
            // simplifier must not take for the other side of a seam.
            const unsigned int lock_options =
                merged.joined.empty() ? 0u : static_cast<unsigned int>(meshopt_SimplifySparse);
            // One part of the triangles simplified towards @p part_target indices: with @p lock, keeping the
            // records it marks where they are and never sloppy, which cannot; else the regular simplifier, then the
            // sloppy one where it stalls.
            const auto simplify_part =
                [&](const std::vector<std::uint32_t>& part, std::size_t part_target, const unsigned char* lock)
            {
                std::vector<std::uint32_t> out(part.size());
                std::size_t count = lock != nullptr ? meshopt_simplifyWithAttributes(out.data(),
                                                                                     part.data(),
                                                                                     part.size(),
                                                                                     positions,
                                                                                     vertices.size(),
                                                                                     stride,
                                                                                     nullptr,
                                                                                     0,
                                                                                     nullptr,
                                                                                     0,
                                                                                     lock,
                                                                                     part_target,
                                                                                     options.max_error,
                                                                                     lock_options,
                                                                                     nullptr)
                                                    : meshopt_simplify(out.data(),
                                                                       part.data(),
                                                                       part.size(),
                                                                       positions,
                                                                       vertices.size(),
                                                                       stride,
                                                                       part_target,
                                                                       options.max_error,
                                                                       0,
                                                                       nullptr);
                if (count == 0)
                {
                    out = part;
                    count = part.size();
                }
                if (lock == nullptr && count > part_target * 2)
                {
                    std::vector<std::uint32_t> sloppy(part.size());
                    const std::size_t loose = meshopt_simplifySloppy(sloppy.data(),
                                                                     part.data(),
                                                                     part.size(),
                                                                     positions,
                                                                     vertices.size(),
                                                                     stride,
                                                                     part_target,
                                                                     options.max_error,
                                                                     nullptr);
                    if (loose > 0 && loose < count)
                    {
                        out = std::move(sloppy);
                        count = loose;
                    }
                }
                out.resize(count);
                return out;
            };
            // A tile's triangles, whose records along the edges it shares are locked, are simplified apart from
            // the rest of the cell, which keeps the sloppy fallback.
            std::vector<std::uint32_t> tile_part;
            std::vector<std::uint32_t> rest_part;
            for (std::size_t triangle = 0; triangle < source_triangles; ++triangle)
            {
                std::array<std::uint32_t, 3> corners{
                    indices[triangle * 3], indices[triangle * 3 + 1], indices[triangle * 3 + 2]};
                if (triangle >= merged.tiles.size() || !merged.tiles[triangle])
                {
                    rest_part.insert(rest_part.end(), corners.begin(), corners.end());
                    continue;
                }
                if (!merged.joined.empty())
                {
                    for (std::uint32_t& corner : corners)
                    {
                        corner = merged.joined[corner];
                    }
                    if (corners[0] == corners[1] || corners[1] == corners[2] || corners[2] == corners[0])
                    {
                        continue;
                    }
                }
                tile_part.insert(tile_part.end(), corners.begin(), corners.end());
            }
            std::vector<unsigned char> locked = merged.locked;
            locked.resize(vertices.size(), 0);
            // The tile's part goes first, towards its share of the target by its triangles, and the rest takes
            // what the tile's part left of the target, no less than its own share, so the cell stays within it
            // where the tile's part can.
            const std::size_t tile_target =
                tile_part.empty()
                    ? 0
                    : std::max<std::size_t>(1, target / 3 * (tile_part.size() / 3) / source_triangles) * 3;
            std::vector<std::uint32_t> simplified =
                tile_part.empty() ? std::vector<std::uint32_t>{} : simplify_part(tile_part, tile_target, locked.data());
            const std::size_t tile_indices = simplified.size();
            if (!rest_part.empty())
            {
                // At least the rest's own share, should the tile's part not get down to its own.
                const std::size_t rest_share =
                    std::max<std::size_t>(1, target / 3 * (rest_part.size() / 3) / source_triangles) * 3;
                const std::size_t rest_target =
                    target > simplified.size() + rest_share ? target - simplified.size() : rest_share;
                const std::vector<std::uint32_t> rest = simplify_part(rest_part, rest_target, nullptr);
                simplified.insert(simplified.end(), rest.begin(), rest.end());
            }
            // Each part in an order of its own, so the tiles' triangles stay first.
            meshopt_optimizeVertexCache(simplified.data(), simplified.data(), tile_indices, vertices.size());
            meshopt_optimizeVertexCache(simplified.data() + tile_indices,
                                        simplified.data() + tile_indices,
                                        simplified.size() - tile_indices,
                                        vertices.size());
            std::vector<vertex_position_uv_normal_tangent> compact(vertices.size());
            const std::size_t used = meshopt_optimizeVertexFetch(
                compact.data(), simplified.data(), simplified.size(), vertices.data(), vertices.size(), stride);
            compact.resize(used);
            return {std::move(compact), std::move(simplified), tile_indices / 3};
        }

        // Makes @p merged, simplified as @p options ask, @p hlod's mesh.
        void set_mesh(cell_hlod& hlod, const merged_meshes& merged, const hlod_options& options)
        {
            simplified_meshes simplified = simplify(merged, options);
            hlod.mesh = mesh_data::from_vertices(simplified.vertices, std::move(simplified.indices));
            hlod.mesh.bounds = hlod.mesh.compute_bounds();
            hlod.tile_triangles = simplified.tile_triangles;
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
                        const source_material& source = merged.materials[merged.triangle_source[source_triangle]];
                        math::vec4 color = source.base_color;
                        math::vec2 rm{source.roughness, source.metalness};
                        if (source.terrain)
                        {
                            // The layers blended by the splat map's weights there, each layer's albedo map
                            // repeating every layer_scale metres of the terrain.
                            math::vec4 weights{1.0f, 0.0f, 0.0f, 0.0f};
                            if (source.splat != nullptr)
                            {
                                weights = sample(*source.splat, source_uv, false);
                            }
                            const float w[4] = {weights.x, weights.y, weights.z, weights.w};
                            const float scales[4] = {
                                source.layer_scale.x, source.layer_scale.y, source.layer_scale.z, source.layer_scale.w};
                            const float roughness[4] = {source.layer_roughness.x,
                                                        source.layer_roughness.y,
                                                        source.layer_roughness.z,
                                                        source.layer_roughness.w};
                            const float total = w[0] + w[1] + w[2] + w[3];
                            color = math::vec4{0.0f, 0.0f, 0.0f, 0.0f};
                            rm = math::vec2{0.0f, 0.0f};
                            for (std::size_t layer = 0; layer < 4 && total > 0.0f; ++layer)
                            {
                                math::vec4 layer_color = source.layer_color[layer];
                                if (source.layers[layer] != nullptr && scales[layer] > 0.0f)
                                {
                                    layer_color =
                                        times(layer_color,
                                              sample(*source.layers[layer],
                                                     (source_uv * source.size + source.layer_origin) / scales[layer],
                                                     true));
                                }
                                color = color + layer_color * (w[layer] / total);
                                rm.x += roughness[layer] * (w[layer] / total);
                            }
                            color.w = 1.0f;
                        }
                        else
                        {
                            if (source.albedo != nullptr)
                            {
                                color = times(color, sample(*source.albedo, source_uv, true));
                            }
                            if (source.orm != nullptr)
                            {
                                const math::vec4 texel = sample(*source.orm, source_uv, false);
                                rm = math::vec2{rm.x * texel.y, rm.y * texel.z};
                            }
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
        const std::optional<hlod_inputs> inputs = collect_hlod_inputs(scene_text, {}, error);
        if (!inputs)
        {
            return std::nullopt;
        }
        const merged_meshes merged = merge_inputs(*inputs, hlod_loaders{.mesh = load_mesh}, options);
        if (merged.indices.empty())
        {
            return std::nullopt;
        }
        cell_hlod hlod;
        hlod.source_triangles = merged.indices.size() / 3;
        hlod.base_color = mean_source_color(merged,
                                            [&load_color](const source_material& material)
                                            {
                                                math::vec4 color = material.base_color;
                                                const hlod_mesh* source = material.mesh;
                                                if (source != nullptr && !source->albedo_map.empty() && load_color)
                                                {
                                                    if (const std::optional<math::vec4> mean =
                                                            load_color(source->albedo_map, source->albedo_guid))
                                                    {
                                                        color = times(color, *mean);
                                                    }
                                                }
                                                return color;
                                            });
        set_mesh(hlod, merged, options);
        return hlod;
    }

    std::optional<cell_hlod> build_textured_cell_hlod(std::string_view scene_text,
                                                      const hlod_loaders& loaders,
                                                      const hlod_options& options,
                                                      const hlod_bake_options& bake,
                                                      std::string* error)
    {
        const std::optional<hlod_inputs> inputs = collect_hlod_inputs(scene_text, loaders.file, error);
        if (!inputs)
        {
            return std::nullopt;
        }
        const merged_meshes merged = merge_inputs(*inputs, loaders, options);
        if (merged.indices.empty())
        {
            return std::nullopt;
        }
        cell_hlod hlod;
        hlod.source_triangles = merged.indices.size() / 3;
        hlod.base_color = mean_source_color(merged, material_mean);
        set_mesh(hlod, merged, options);
        mesh_data unwrapped = hlod.mesh;
        if (unwrap(unwrapped, bake))
        {
            hlod.mesh = std::move(unwrapped);
            hlod.textures = bake_textures(hlod.mesh, merged, bake, hlod.base_color);
        }
        return hlod;
    }

    std::optional<cell_hlod> build_parent_hlod(const std::vector<const cell_hlod*>& children,
                                               const hlod_options& options,
                                               const hlod_bake_options& bake)
    {
        merged_meshes merged;
        for (const cell_hlod* child : children)
        {
            if (child == nullptr)
            {
                continue;
            }
            source_material material;
            if (child->textures)
            {
                // The baked roughness and metalness stand as they are: the ORM map's are the factors' products.
                material.metalness = 1.0f;
                material.albedo = &child->textures->base_color;
                material.orm = &child->textures->orm;
            }
            else
            {
                material.base_color = child->base_color;
            }
            const std::size_t first_triangle = merged.triangle_source.size();
            append(merged, child->mesh, math::mat4{}, add_material(merged, material));
            if (child->tile_triangles > 0)
            {
                merged.tiles.resize(first_triangle, false);
                merged.tiles.resize(std::min(first_triangle + child->tile_triangles, merged.triangle_source.size()),
                                    true);
            }
        }
        if (merged.indices.empty())
        {
            return std::nullopt;
        }
        join_tiles(merged);
        cell_hlod hlod;
        for (const cell_hlod* child : children)
        {
            hlod.source_triangles += child != nullptr ? child->source_triangles : 0;
        }
        hlod.base_color = mean_source_color(merged, material_mean);
        set_mesh(hlod, merged, options);
        mesh_data unwrapped = hlod.mesh;
        if (unwrap(unwrapped, bake))
        {
            hlod.mesh = std::move(unwrapped);
            hlod.textures = bake_textures(hlod.mesh, merged, bake, hlod.base_color);
        }
        return hlod;
    }
} // namespace assets
