// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "engine"

#include <runtime/lighting_bake.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <system_error>
#include <vector>

#include <alpha/config.hpp>
#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/half_float_texture.hpp>
#include <assets/irradiance_volume.hpp>
#include <assets/lightmap_bake.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/scene_objects.hpp>
#include <assets/vertex.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/math.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#endif
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/staged_files.hpp>

namespace runtime
{
    namespace
    {
        // Why a scene that holds objects back is not baked: its meshes are matched to its file's nodes by name and
        // index, which a partly loaded scene does not share with the whole file, so a bake could write into a
        // held-back object's file.
        std::string held_back_refusal(const scene& scene)
        {
            return "the scene is loaded in part (" + std::to_string(scene.held_back_objects().size()) +
                   " of its objects held back); load the rest before baking";
        }

        namespace math = core::math;

        // One mesh of the bake: its component, and its geometry as the source
        // model gives it, placed in the world.
        struct baked_mesh
        {
            // The mesh's node, which the bake finds the component on again
            // once the light is traced, and the component as found then.
            node_handle owner;
            mesh_component* component{nullptr};
            std::vector<math::vec3> positions;
            std::vector<math::vec3> normals;
            std::vector<math::vec2> uvs;
            std::vector<uint32_t> indices;
            // The resolution the model's lightmap UVs were laid out for.
            uint32_t unwrap_size{0};
            math::vec3 albedo{0.5f, 0.5f, 0.5f};
            math::vec3 emissive{0.0f, 0.0f, 0.0f};
            float area{0.0f};
        };

        math::vec3 transform_point(const math::mat4& m, const math::vec3& p)
        {
            const math::vec4 placed = m * math::vec4{p.x, p.y, p.z, 1.0f};
            return math::vec3{placed.x, placed.y, placed.z};
        }

        math::vec3 transform_direction(const math::mat4& m, const math::vec3& d)
        {
            const math::vec4 placed = m * math::vec4{d.x, d.y, d.z, 0.0f};
            return math::vec3{placed.x, placed.y, placed.z};
        }

        bool finite(const math::vec3& v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        // The colours a material gives its surfaces in the bake: a standard
        // material's base and emissive colours, a mid grey for any other.
        void surface_of(const rendering_engine::material* material, baked_mesh& mesh)
        {
            const auto* standard = dynamic_cast<const rendering_engine::standard_material*>(material);
            if (standard == nullptr)
            {
                return;
            }
            const assets::color base = standard->base_color();
            const float diffuse = 1.0f - standard->metalness();
            mesh.albedo = math::vec3{static_cast<float>(base.r) / 255.0f,
                                     static_cast<float>(base.g) / 255.0f,
                                     static_cast<float>(base.b) / 255.0f} *
                          diffuse;
            const assets::color glow = standard->emissive();
            mesh.emissive = math::vec3{static_cast<float>(glow.r) / 255.0f,
                                       static_cast<float>(glow.g) / 255.0f,
                                       static_cast<float>(glow.b) / 255.0f} *
                            standard->emissive_intensity();
        }

        // Whether @p owner moves on its own: a rigid body other than a static
        // one, a character controller, a navigation agent or an animator, the
        // rule the world's HLOD build follows.
        bool moves(node& owner)
        {
            if (owner.get_component<animator_component>() != nullptr)
            {
                return true;
            }
#if ALPHA_WITH_PHYSICS
            if (owner.get_component<character_controller_component>() != nullptr ||
                owner.get_component<nav_agent_component>() != nullptr)
            {
                return true;
            }
            if (const rigidbody_component* body = owner.get_component<rigidbody_component>();
                body != nullptr && body->type() != physics::body_type::static_body)
            {
                return true;
            }
#endif
            return false;
        }

        // Whether @p owner stands still: neither it nor a node above it moves.
        bool still(node& owner)
        {
            for (node* at = &owner; at != nullptr; at = at->parent())
            {
                if (moves(*at))
                {
                    return false;
                }
            }
            return true;
        }

        // Whether @p owner belongs to the scene whose root is @p root: its
        // chain of parents ends there, and no node of it is being destroyed.
        bool in_scene(const node& owner, const node& root)
        {
            const node* at = &owner;
            for (; at != nullptr && at != &root; at = at->parent())
            {
                if (at->is_destroy_pending())
                {
                    return false;
                }
            }
            return at == &root;
        }

        // Whether a mesh takes part: in its scene, effectively active, still, outside a
        // prefab instance (whose fields its prefab owns), drawn opaque (a
        // blended surface neither takes light nor blocks it; an alpha-tested
        // one counts as solid), placed, unskinned and unmorphed, from a model
        // file with lightmap UVs.
        bool bakeable(node& owner, const mesh_component& component, const node& root)
        {
            const rendering_engine::mesh_asset* geometry = component.mesh().get();
            const rendering_engine::material* material = component.material();
            return in_scene(owner, root) && owner.is_effective_active() && still(owner) &&
                   owner.get_component<prefab_node_component>() == nullptr && geometry != nullptr &&
                   !geometry->lightmap_uvs.empty() && geometry->morph_target_count == 0 &&
                   (material == nullptr || (!material->is_skinned() && !material->params().transparent)) &&
                   geometry->key.starts_with("gltf:") && geometry->key.find('#') != std::string::npos;
        }

        // A model's primitives as a tools build's loose import gives them,
        // lightmap UVs included, read again from its source file.
        struct source_model
        {
            std::vector<assets::gltf_primitive> primitives;
            uint32_t unwrap_size{0};
        };

        std::optional<source_model>
        read_source_model(const model_index& models, const std::string& key, std::string& error)
        {
            const assets::asset_record* record = models.find(key);
            if (record == nullptr)
            {
                error = "the asset database lists no model for " + key;
                return std::nullopt;
            }
            const std::string& path = record->path;
            std::optional<assets::model_lightmap_settings> lightmap =
                assets::read_model_lightmap_settings(record->settings, error);
            if (!lightmap.has_value())
            {
                return std::nullopt;
            }
            assets::gltf_import_options import_options;
            import_options.lightmap_uvs = lightmap->enabled;
            try
            {
                assets::gltf_document document = assets::import_gltf(core::os::utf8_path(path), import_options);
                if (lightmap->enabled && !assets::complete_lightmap_uvs(document.primitives, lightmap->unwrap, error))
                {
                    error = "could not unwrap " + path + ": " + error;
                    return std::nullopt;
                }
                return source_model{std::move(document.primitives), lightmap->unwrap.resolution};
            }
            catch (const std::exception& e)
            {
                error = "could not read " + path + ": " + e.what();
                return std::nullopt;
            }
        }

        // Fills @p mesh from the primitive of @p model that @p key names,
        // placed by @p model_matrix; false when the model has no such
        // primitive with lightmap UVs.
        bool fill_geometry(const source_model& model,
                           const std::string& key,
                           const math::mat4& model_matrix,
                           baked_mesh& mesh)
        {
            const auto found = std::find_if(model.primitives.begin(),
                                            model.primitives.end(),
                                            [&](const assets::gltf_primitive& p) { return p.key == key; });
            if (found == model.primitives.end() || found->geometry.lightmap_uvs.empty())
            {
                return false;
            }
            const assets::mesh_data& data = found->geometry;
            const std::size_t count = data.vertex_stride != 0 ? data.vertex_bytes.size() / data.vertex_stride : 0;
            if (count != data.lightmap_uvs.size())
            {
                return false;
            }
            const std::ptrdiff_t normal_at = assets::vertex_normal_offset(data.format);
            const math::mat4 normal_matrix = math::transpose(math::inverse(model_matrix));
            mesh.positions.resize(count);
            mesh.normals.assign(count, math::vec3{0.0f, 0.0f, 1.0f});
            for (std::size_t v = 0; v < count; ++v)
            {
                const std::byte* record = data.vertex_bytes.data() + v * data.vertex_stride;
                math::vec3 p;
                std::memcpy(&p, record, sizeof(p));
                mesh.positions[v] = transform_point(model_matrix, p);
                if (normal_at >= 0 && static_cast<std::size_t>(normal_at) + sizeof(math::vec3) <= data.vertex_stride)
                {
                    math::vec3 n;
                    std::memcpy(&n, record + normal_at, sizeof(n));
                    const math::vec3 placed = transform_direction(normal_matrix, n);
                    const float length = math::length(placed);
                    if (length > 0.0f && std::isfinite(length))
                    {
                        mesh.normals[v] = placed / length;
                    }
                }
            }
            const std::size_t full = data.lods.empty() ? data.indices.size() : data.lods.front().index_count;
            mesh.indices.assign(data.indices.begin(),
                                data.indices.begin() +
                                    static_cast<std::ptrdiff_t>(std::min(full, data.indices.size())));
            mesh.uvs = data.lightmap_uvs;
            mesh.unwrap_size = model.unwrap_size;
            // Triangles with a corner off the end or not finite are dropped.
            std::vector<uint32_t> kept;
            kept.reserve(mesh.indices.size());
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            {
                const uint32_t a = mesh.indices[i];
                const uint32_t b = mesh.indices[i + 1];
                const uint32_t c = mesh.indices[i + 2];
                if (a >= count || b >= count || c >= count || !finite(mesh.positions[a]) ||
                    !finite(mesh.positions[b]) || !finite(mesh.positions[c]))
                {
                    continue;
                }
                kept.insert(kept.end(), {a, b, c});
                mesh.area += 0.5f * math::length(math::cross(mesh.positions[b] - mesh.positions[a],
                                                             mesh.positions[c] - mesh.positions[a]));
            }
            mesh.indices = std::move(kept);
            return !mesh.indices.empty();
        }

        // Whether @p text, a relative path the caller names, stays under the
        // content root: neither absolute nor stepping up through "..".
        bool stays_inside(std::string_view text)
        {
            const std::filesystem::path path = core::os::utf8_path(std::string{text});
            if (path.is_absolute() || path.has_root_name() || path.has_root_directory())
            {
                return false;
            }
            for (const std::filesystem::path& part : path)
            {
                if (part == "..")
                {
                    return false;
                }
            }
            return true;
        }

        // The default stem of a scene's lightmaps: its file's path under the
        // content root without the extensions, folders joined by
        // underscores, so scenes of one name in two folders do not collide.
        std::string default_stem(const scene& target)
        {
            if (target.source_path().empty())
            {
                return "scene";
            }
            const std::filesystem::path& path = target.source_path();
            std::string stem = core::os::path_to_utf8(path.filename());
            if (const std::size_t dot = stem.find('.'); dot != std::string::npos && dot > 0)
            {
                stem.resize(dot);
            }
            std::string folders = core::os::generic_path_to_utf8(path.parent_path());
            std::replace(folders.begin(), folders.end(), '/', '_');
            return folders.empty() ? stem : folders + "_" + stem;
        }

        // A progress callback that logs every tenth of the way and passes
        // each fraction on to @p report.
        rendering_engine::lightmap_bake_progress logged(const rendering_engine::lightmap_bake_progress& report)
        {
            auto logged_tenths = std::make_shared<int>(0);
            return [report, logged_tenths](float fraction)
            {
                const int tenths = static_cast<int>(std::floor(fraction * 10.0f + 1e-4f));
                if (tenths > *logged_tenths)
                {
                    *logged_tenths = tenths;
                    LOG_INF("bake_lighting: %d%%", tenths * 10);
                    // The frame loop buffers the log; a bake spans no frame.
                    core::logging::flush();
                }
                return !report || report(fraction);
            };
        }

        // The first component of type @p type of a scene entry: a node holds
        // one of each, and a load gathers a node's behaviours into one
        // component, so its place in the list is not kept.
        nlohmann::ordered_json* component_of(nlohmann::ordered_json& entry, std::string_view type)
        {
            const auto components = entry.find("components");
            if (components == entry.end() || !components->is_array())
            {
                return nullptr;
            }
            for (nlohmann::ordered_json& component : *components)
            {
                if (component.is_object() && component.value("type", std::string{}) == type)
                {
                    return &component;
                }
            }
            return nullptr;
        }

        // An asset reference to the file at @p path as a save writes it: the
        // file's GUID beside the path when @p database knows one.
        nlohmann::ordered_json encoded_reference(const std::string& path, const assets::asset_database* database)
        {
            std::string reference = file_reference(path);
            if (database != nullptr)
            {
                if (const std::optional<core::guid> id = referenced_guid(*database, reference))
                {
                    nlohmann::ordered_json out = nlohmann::ordered_json::object();
                    out["guid"] = id->to_string();
                    out["path"] = reference;
                    return out;
                }
            }
            return reference;
        }

        // The entry's component @p written's fields, made an object when it
        // has none, or null when they are not an object.
        nlohmann::ordered_json* fields_of(nlohmann::ordered_json* written)
        {
            if (written == nullptr || (written->contains("fields") && !(*written)["fields"].is_object()))
            {
                return nullptr;
            }
            return &(*written)["fields"];
        }

        // Whether a save of the scene writes @p child as an entry of its own
        // under its parent: not when its destroy is pending, nor when it is a
        // node of the prefab instance its parent is the root of, which the
        // instance's entry stands for (runtime/scene_serializer.cpp).
        bool saved_as_entry(const node& child)
        {
            if (child.is_destroy_pending())
            {
                return false;
            }
            const node* parent = child.parent();
            return parent == nullptr || !parent->has_component<prefab_instance_component>() ||
                   !child.has_component<prefab_node_component>();
        }

        // @p target's path of names from @p root, each with its index among
        // the siblings of the same name before it that a save writes as
        // entries: the key entries_by_path gives its entry in a save of its
        // scene. Empty when a save writes no entry of @p target's own: when
        // its chain does not end at @p root, when it or a node above it is
        // being destroyed, or when it or a node above it belongs to a prefab
        // instance below the instance's root (a node of the prefab, which
        // the instance's entry stands for, or a node added below one, which
        // the save drops).
        std::optional<std::string> node_path(const node& target, const node& root)
        {
            std::vector<const node*> chain;
            const node* at = &target;
            for (; at != nullptr && at != &root; at = at->parent())
            {
                chain.push_back(at);
            }
            if (at != &root)
            {
                return std::nullopt;
            }
            std::string path;
            for (auto link = chain.rbegin(); link != chain.rend(); ++link)
            {
                const node& self = **link;
                if (!saved_as_entry(self))
                {
                    return std::nullopt;
                }
                int index = 0;
                for (const node* sibling : self.parent()->children())
                {
                    if (sibling == &self)
                    {
                        break;
                    }
                    if (sibling != nullptr && sibling->name() == self.name() && saved_as_entry(*sibling))
                    {
                        ++index;
                    }
                }
                path += "/";
                path += std::string{self.name().view()};
                path += "#";
                path += std::to_string(index);
            }
            return path;
        }

        // Each node entry of a scene document by its path of names from the
        // root, each with its index among the siblings of the same name; a
        // prefab instance's entry stands for itself only.
        std::map<std::string, nlohmann::ordered_json*> entries_by_path(nlohmann::ordered_json& document)
        {
            std::map<std::string, nlohmann::ordered_json*> by_path;
            nlohmann::ordered_json* nodes = document.contains("nodes") ? &document["nodes"] : nullptr;
            if (nodes == nullptr || !nodes->is_array())
            {
                return by_path;
            }
            std::map<int64_t, std::string> path_of_id;
            std::map<std::string, int> seen;
            for (nlohmann::ordered_json& entry : *nodes)
            {
                if (!entry.is_object())
                {
                    continue;
                }
                std::string parent_path;
                if (const auto parent = entry.find("parent"); parent != entry.end() && parent->is_number_integer())
                {
                    if (const auto up = path_of_id.find(parent->get<int64_t>()); up != path_of_id.end())
                    {
                        parent_path = up->second;
                    }
                }
                const std::string name = entry.value("name", std::string{});
                std::string base = parent_path;
                base += "/";
                base += name;
                const int index = seen[base]++;
                std::string path = base;
                path += "#";
                path += std::to_string(index);
                if (const auto id = entry.find("id"); id != entry.end() && id->is_number_integer())
                {
                    path_of_id[id->get<int64_t>()] = path;
                }
                by_path[path] = &entry;
            }
            return by_path;
        }

        // A volume to bake: its component, its pose without scale, and its
        // grid.
        struct baked_volume
        {
            irradiance_volume_component* component{nullptr};
            math::mat4 pose{1.0f};
            math::vec3 size{1.0f};
            std::array<uint32_t, 3> counts{2, 2, 2};
            // The volume's node, which the bake finds the component on again
            // once the light is traced.
            node_handle owner;
        };

        math::mat4 without_scale(const math::mat4& m)
        {
            math::mat4 pose = m;
            float* columns = pose.data();
            for (std::size_t column = 0; column < 3; ++column)
            {
                float* axis = columns + column * 4;
                const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
                if (length > 0.0f)
                {
                    axis[0] /= length;
                    axis[1] /= length;
                    axis[2] /= length;
                }
            }
            return pose;
        }

        // Whether @p path is @p prefix, a number and @p suffix: a file of a
        // bake's numbered set.
        bool numbered(std::string_view path, std::string_view prefix, std::string_view suffix)
        {
            return path.starts_with(prefix) && path.ends_with(suffix) && path.size() > prefix.size() + suffix.size() &&
                   std::all_of(path.begin() + static_cast<std::ptrdiff_t>(prefix.size()),
                               path.end() - static_cast<std::ptrdiff_t>(suffix.size()),
                               [](char c) { return c >= '0' && c <= '9'; });
        }
    } // namespace

    // A bake in progress: its scene and options, what the preparation found
    // (the meshes, the volumes, the texels and the light they trace), the
    // trace running and the light of those done, and where the bake stands.
    struct lighting_bake_job::impl
    {
        scene* bake_scene{nullptr};
        lighting_bake_options options;
        const engine_services* services{nullptr};
        std::vector<baked_mesh> meshes;
        std::vector<baked_volume> volumes;
        std::vector<rendering_engine::lightmap_bake_triangle> triangles;
        assets::lightmap_layout layout;
        std::vector<assets::lightmap_texel> texels;
        std::vector<rendering_engine::light_proxy> lights;
        rendering_engine::lightmap_trace_options trace;
        std::vector<assets::lightmap_texel> probe_texels;
        rendering_engine::lightmap_trace_options measure;
        float lightmap_share{0.0f};
        float light_share{0.0f};
        rendering_engine::lightmap_bake_progress progress;
        std::unique_ptr<rendering_engine::lightmap_baker> baker;
        std::unique_ptr<rendering_engine::lightmap_trace> running;
        std::size_t phase{0};
        std::optional<std::vector<math::vec3>> light{std::in_place};
        std::vector<math::vec3> probe_light;
        std::vector<math::vec3> probe_distances;
        status state{status::running};
        float fraction{0.0f};
        std::optional<lighting_bake_result> result;
        std::string error;
    };

    bool lighting_bake_job::prepare(std::string& error)
    {
        impl& job = *m_impl;
        scene& scene = *job.bake_scene;
        const lighting_bake_options& options = job.options;
        const engine_services* services = scene.services();
        job.services = services;
        if (!scene.held_back_objects().empty())
        {
            error = held_back_refusal(scene);
            return false;
        }
        if (services == nullptr || services->gpu == nullptr)
        {
            error = "the scene has no engine with a GPU device behind it";
            return false;
        }
        if (services->asset_database == nullptr || services->asset_database->cooked())
        {
            error = "there is no content root to write lightmaps into (cooked content cannot be baked)";
            return false;
        }
        if (options.resolution == 0 || (options.resolution & (options.resolution - 1)) != 0)
        {
            error = "the lightmap resolution is not a power of two";
            return false;
        }
        const uint32_t page_size =
            services->settings != nullptr ? services->settings->graphics.lightmap_page_size : options.resolution;
        if (options.resolution > page_size)
        {
            error = "the lightmap resolution " + std::to_string(options.resolution) +
                    " is larger than graphics.lightmap_page_size (" + std::to_string(page_size) +
                    "), so the lightmaps could not be drawn";
            return false;
        }
        if (!stays_inside(options.directory) || !stays_inside(options.name) ||
            options.name.find_first_of("/\\") != std::string::npos)
        {
            error = "the lightmaps' directory must be a relative path under the content root and their name a plain "
                    "file name";
            return false;
        }

        // The meshes, read again from their models and placed in the world.
        const model_index model_records{*services->asset_database};
        std::map<std::string, std::optional<source_model>> models;
        std::vector<baked_mesh>& meshes = job.meshes;
        std::string read_error;
        scene.each<mesh_component>(
            [&](node& owner, mesh_component& component)
            {
                if (!read_error.empty() || !bakeable(owner, component, scene.root))
                {
                    return;
                }
                const std::string& key = component.mesh()->key;
                const std::string file = key.substr(0, key.rfind('#'));
                auto [entry, inserted] = models.try_emplace(file);
                if (inserted)
                {
                    entry->second = read_source_model(model_records, key, read_error);
                }
                if (!entry->second.has_value())
                {
                    return;
                }
                baked_mesh mesh;
                mesh.owner = owner.handle();
                mesh.component = &component;
                if (!fill_geometry(*entry->second, key, owner.world_matrix(), mesh))
                {
                    LOG_WRN("bake_lighting: node '%s' draws %s, which its model gives no lightmap UVs; left out",
                            std::string{owner.name().view()}.c_str(),
                            key.c_str());
                    return;
                }
                surface_of(component.material(), mesh);
                meshes.push_back(std::move(mesh));
            });
        if (!read_error.empty())
        {
            error = read_error;
            return false;
        }
        // The volumes, each a grid of probes through its box; one inside a
        // prefab instance is left as it is, as a mesh there is.
        std::vector<baked_volume>& volumes = job.volumes;
        scene.each<irradiance_volume_component>(
            [&](node& owner, irradiance_volume_component& component)
            {
                if (!in_scene(owner, scene.root) || !owner.is_effective_active() ||
                    owner.get_component<prefab_node_component>() != nullptr)
                {
                    return;
                }
                volumes.push_back(baked_volume{&component,
                                               without_scale(owner.world_matrix()),
                                               component.size(),
                                               component.probe_counts(),
                                               owner.handle()});
            });
        if (meshes.empty() && volumes.empty())
        {
            error = "the scene has no active, still, opaque mesh of a model with lightmap UVs (a model whose meta sets "
                    "\"lightmap\") and no irradiance volume";
            return false;
        }

        // Where each mesh goes, and the texels it covers.
        std::vector<float> areas;
        std::vector<uint32_t> unwrap_sizes;
        std::vector<assets::lightmap_bake_mesh> sources;
        std::vector<rendering_engine::lightmap_bake_triangle>& triangles = job.triangles;
        for (const baked_mesh& mesh : meshes)
        {
            areas.push_back(mesh.area);
            unwrap_sizes.push_back(mesh.unwrap_size);
            sources.push_back(assets::lightmap_bake_mesh{mesh.positions, mesh.normals, mesh.uvs, mesh.indices});
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            {
                triangles.push_back(rendering_engine::lightmap_bake_triangle{mesh.positions[mesh.indices[i]],
                                                                             mesh.positions[mesh.indices[i + 1]],
                                                                             mesh.positions[mesh.indices[i + 2]],
                                                                             mesh.albedo,
                                                                             mesh.emissive});
            }
        }
        assets::lightmap_layout_options layout_options;
        layout_options.resolution = options.resolution;
        layout_options.texels_per_unit = options.texels_per_unit;
        job.layout = meshes.empty() ? assets::lightmap_layout{}
                                    : assets::pack_lightmap_charts(areas, layout_options, unwrap_sizes);
        const assets::lightmap_layout& layout = job.layout;
        job.texels = assets::rasterize_lightmap_texels(sources, layout, options.resolution);
        const std::vector<assets::lightmap_texel>& texels = job.texels;

        // The scene's lights; the sky is the caller's, else the environment's
        // cube, else the ambient lights' sum.
        std::vector<rendering_engine::light_proxy>& lights = job.lights;
        job.trace = options.trace;
        rendering_engine::lightmap_trace_options& trace = job.trace;
        math::vec3 ambient{0.0f};
        if (rendering_engine::render_world* world = scene.world(); world != nullptr)
        {
            std::vector<const rendering_engine::light_proxy*> enabled;
            world->collect_enabled_lights(enabled);
            for (const rendering_engine::light_proxy* light : enabled)
            {
                if (light->type == rendering_engine::light_type::ambient)
                {
                    ambient += light->color * light->intensity;
                }
                else
                {
                    // The proxy is placed in render space; the bake works in
                    // the world's.
                    rendering_engine::light_proxy placed = *light;
                    placed.position += math::vec3{world->render_origin()};
                    lights.push_back(placed);
                }
            }
            if (!trace.sky_cube.valid() && !options.sky.has_value() && world->environment() != nullptr)
            {
                trace.sky_cube = world->environment()->skybox();
            }
        }
        trace.sky = options.sky.value_or(ambient);
        const char* sky_source = options.trace.sky_cube.valid() || options.sky.has_value() ? "the caller's"
                                 : trace.sky_cube.valid()                                  ? "the environment's"
                                                                                           : "the ambient light";

        // Every probe's texels: its position and each texel's direction,
        // turned with its volume, so the same tracer measures the light
        // arriving about each direction and the distances along it.
        std::vector<assets::lightmap_texel>& probe_texels = job.probe_texels;
        for (const baked_volume& volume : volumes)
        {
            const uint32_t probes = volume.counts[0] * volume.counts[1] * volume.counts[2];
            for (uint32_t probe = 0; probe < probes; ++probe)
            {
                const math::vec3 at =
                    transform_point(volume.pose, assets::irradiance_probe_position(volume.counts, volume.size, probe));
                for (uint32_t y = 0; y < assets::irradiance_probe_texels; ++y)
                {
                    for (uint32_t x = 0; x < assets::irradiance_probe_texels; ++x)
                    {
                        assets::lightmap_texel texel;
                        texel.position = at;
                        texel.normal = transform_direction(volume.pose, assets::irradiance_probe_texel_direction(x, y));
                        probe_texels.push_back(texel);
                    }
                }
            }
        }

        LOG_INF("bake_lighting: tracing %zu texels of %zu meshes (%zu triangles, %zu lights) into %u lightmaps, and "
                "%zu probes of %zu irradiance volumes, the sky %s",
                texels.size(),
                meshes.size(),
                triangles.size(),
                lights.size(),
                layout.lightmap_count,
                probe_texels.size() / (assets::irradiance_probe_texels * assets::irradiance_probe_texels),
                volumes.size(),
                sky_source);
        // Each part's share of the progress, by the texels it traces (a
        // probe's texels twice: its light, then its distances).
        const auto weight = static_cast<float>(texels.size() + 2 * probe_texels.size());
        job.lightmap_share = weight > 0.0f ? static_cast<float>(texels.size()) / weight : 0.0f;
        job.light_share = weight > 0.0f ? static_cast<float>(probe_texels.size()) / weight : 0.0f;
        job.progress = logged(options.progress);
        // Each volume's distances reach twice its widest spacing, past the
        // probes around it; one reach serves every volume, the largest, so
        // the trace is one run of dispatches.
        job.measure = trace;
        job.measure.quantity = rendering_engine::lightmap_trace_quantity::distance;
        job.measure.reach = 0.0f;
        for (const baked_volume& volume : volumes)
        {
            const std::array<float, 3> extent{volume.size.x, volume.size.y, volume.size.z};
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                job.measure.reach =
                    std::max(job.measure.reach, 2.0f * extent[axis] / static_cast<float>(volume.counts[axis] - 1));
            }
        }
        job.baker = std::make_unique<rendering_engine::lightmap_baker>(*services->gpu);
        return true;
    }

    std::optional<lighting_bake_result> lighting_bake_job::finish(std::string& error)
    {
        impl& job = *m_impl;
        scene& scene = *job.bake_scene;
        const lighting_bake_options& options = job.options;
        const engine_services* services = job.services;
        std::vector<baked_mesh>& meshes = job.meshes;
        std::vector<baked_volume>& volumes = job.volumes;
        const assets::lightmap_layout& layout = job.layout;
        const std::vector<assets::lightmap_texel>& texels = job.texels;
        const std::optional<std::vector<math::vec3>>& light = job.light;
        const std::vector<math::vec3>& probe_light = job.probe_light;
        const std::vector<math::vec3>& probe_distances = job.probe_distances;

        // The components, found again on their nodes: the scene may have
        // changed while the light was traced, and a node that went, or lost
        // its mesh or volume, fails the bake before anything is written.
        for (baked_mesh& mesh : meshes)
        {
            node* owner = mesh.owner.get();
            mesh.component = owner != nullptr ? owner->get_component<mesh_component>() : nullptr;
            if (mesh.component == nullptr)
            {
                error = "a node whose mesh the bake traced was destroyed, or lost its mesh, while the bake ran";
                return std::nullopt;
            }
        }
        for (baked_volume& volume : volumes)
        {
            node* owner = volume.owner.get();
            volume.component = owner != nullptr ? owner->get_component<irradiance_volume_component>() : nullptr;
            if (volume.component == nullptr)
            {
                error = "a node whose irradiance volume the bake traced was destroyed, or lost its volume, while the "
                        "bake ran";
                return std::nullopt;
            }
        }

        // Every page finished in memory first, so nothing is written for a
        // bake that cannot finish.
        const std::string stem = options.name.empty() ? default_stem(scene) : options.name;
        const std::filesystem::path directory =
            services->asset_database->root() / core::os::utf8_path(options.directory);
        const auto file_of = [&](uint32_t page) { return stem + "_" + std::to_string(page) + ".lightmap.ktx2"; };
        const auto volume_file_of = [&](std::size_t volume)
        { return stem + "_volume_" + std::to_string(volume) + ".irradiance.ktx2"; };
        const auto reference_of = [&](const std::string& file)
        {
            return options.directory.empty()
                       ? file
                       : core::os::generic_path_to_utf8(core::os::utf8_path(options.directory) / file);
        };
        std::vector<std::vector<std::byte>> pages;
        std::size_t first = 0;
        for (uint32_t page = 0; page < layout.lightmap_count; ++page)
        {
            std::size_t last = first;
            while (last < texels.size() && texels[last].lightmap == page)
            {
                ++last;
            }
            const std::span<const assets::lightmap_texel> page_texels{texels.data() + first, last - first};
            const std::span<const math::vec3> page_light{light->data() + first, last - first};
            pages.push_back(assets::encode_half_float_texture(
                assets::finish_lightmap(options.resolution, page_texels, page_light)));
            if (pages.back().empty())
            {
                error = "could not encode lightmap " + std::to_string(page);
                return std::nullopt;
            }
            first = last;
        }

        // Each volume made from its probes' texels, in memory as well.
        std::vector<std::vector<std::byte>> volume_files;
        std::size_t probe_first = 0;
        std::size_t probe_count = 0;
        for (const baked_volume& volume : volumes)
        {
            const std::size_t count = static_cast<std::size_t>(volume.counts[0]) * volume.counts[1] * volume.counts[2] *
                                      assets::irradiance_probe_texels * assets::irradiance_probe_texels;
            std::vector<math::vec2> moments;
            moments.reserve(count);
            for (std::size_t i = probe_first; i < probe_first + count; ++i)
            {
                moments.emplace_back(probe_distances[i].x, probe_distances[i].y);
            }
            const assets::irradiance_volume baked =
                assets::make_irradiance_volume(volume.counts,
                                               volume.size,
                                               std::span<const math::vec3>{probe_light.data() + probe_first, count},
                                               moments);
            probe_first += count;
            probe_count += baked.probe_count();
            volume_files.push_back(assets::encode_irradiance_volume(baked));
            if (volume_files.back().empty())
            {
                error = "could not encode irradiance volume " + std::to_string(volume_files.size() - 1);
                return std::nullopt;
            }
        }

        // The meshes that still name a page of this name and that this bake
        // leaves out (inactive, moving or blended): they lose it, since the
        // page they name is laid out again or goes. Prefab instances' meshes
        // are left as they are, since their prefab owns their fields.
        std::vector<mesh_component*> left_out;
        std::vector<const node*> touched;
        scene.each<mesh_component>(
            [&](node& owner, mesh_component& component)
            {
                if (std::any_of(meshes.begin(),
                                meshes.end(),
                                [&](const baked_mesh& mesh) { return mesh.component == &component; }))
                {
                    touched.push_back(&owner);
                    return;
                }
                const std::shared_ptr<const lightmap_asset>& held = component.lightmap();
                if (held == nullptr || owner.get_component<prefab_node_component>() != nullptr ||
                    !in_scene(owner, scene.root))
                {
                    return;
                }
                if (numbered(held->path, reference_of(stem + "_"), ".lightmap.ktx2"))
                {
                    left_out.push_back(&component);
                    touched.push_back(&owner);
                }
            });
        // The same for volumes that still name a volume of this name.
        std::vector<irradiance_volume_component*> volumes_left_out;
        scene.each<irradiance_volume_component>(
            [&](node& owner, irradiance_volume_component& component)
            {
                if (std::any_of(volumes.begin(),
                                volumes.end(),
                                [&](const baked_volume& volume) { return volume.component == &component; }))
                {
                    touched.push_back(&owner);
                    return;
                }
                const std::shared_ptr<const irradiance_volume_asset>& held = component.baked();
                if (held == nullptr || owner.get_component<prefab_node_component>() != nullptr ||
                    !in_scene(owner, scene.root))
                {
                    return;
                }
                if (numbered(held->path, reference_of(stem + "_volume_"), ".irradiance.ktx2"))
                {
                    volumes_left_out.push_back(&component);
                    touched.push_back(&owner);
                }
            });

        // The scene file, when one takes the result, must hold every node
        // this changes before any file is touched.
        if (!options.scene_file.empty() && !write_baked_lightmaps(scene, options.scene_file, error, true, touched))
        {
            return std::nullopt;
        }

        // The pages written beside their final names and moved in, the pages
        // they replace kept aside until the bake is done (staged_files).
        std::error_code ignored;
        std::filesystem::create_directories(directory, ignored);
        std::vector<std::filesystem::path> targets;
        targets.reserve(layout.lightmap_count + volumes.size());
        for (uint32_t page = 0; page < layout.lightmap_count; ++page)
        {
            targets.push_back(directory / file_of(page));
        }
        for (std::size_t volume = 0; volume < volumes.size(); ++volume)
        {
            targets.push_back(directory / volume_file_of(volume));
        }
        std::vector<std::vector<std::byte>> contents = std::move(pages);
        contents.insert(
            contents.end(), std::make_move_iterator(volume_files.begin()), std::make_move_iterator(volume_files.end()));
        // A meta beside a page's name before the bake (an earlier page's, or
        // one a page removed by hand left) keeps its GUID whatever happens.
        std::set<std::filesystem::path> metas_before;
        for (const std::filesystem::path& target : targets)
        {
            std::filesystem::path meta = target;
            meta += ".meta";
            if (std::filesystem::exists(meta, ignored))
            {
                metas_before.insert(std::move(meta));
            }
        }
        staged_files staged;
        if (!staged.stage(targets, contents, error) || !staged.swap(error))
        {
            return std::nullopt;
        }
        // A failure from here on, an exception too, puts every file back,
        // removes the metas the scan gave files that had none before, and
        // gives every touched mesh back the lightmap it had and every
        // touched volume the probes it had.
        struct held_lightmap
        {
            mesh_component* component;
            std::shared_ptr<const lightmap_asset> lightmap;
            math::vec4 scale_offset;
        };
        std::vector<held_lightmap> before;
        before.reserve(meshes.size() + left_out.size());
        for (const baked_mesh& mesh : meshes)
        {
            before.push_back({mesh.component, mesh.component->lightmap(), mesh.component->lightmap_scale_offset()});
        }
        for (mesh_component* component : left_out)
        {
            before.push_back({component, component->lightmap(), component->lightmap_scale_offset()});
        }
        std::vector<std::pair<irradiance_volume_component*, std::shared_ptr<const irradiance_volume_asset>>>
            volumes_before;
        volumes_before.reserve(volumes.size() + volumes_left_out.size());
        for (const baked_volume& volume : volumes)
        {
            volumes_before.emplace_back(volume.component, volume.component->baked());
        }
        for (irradiance_volume_component* component : volumes_left_out)
        {
            volumes_before.emplace_back(component, component->baked());
        }
        // The pages that had no file before, taken now: putting back forgets
        // them. An undo that threw part way runs again from the catch below,
        // and one that finished does not.
        const std::vector<std::filesystem::path> created = staged.created();
        bool undone = false;
        const auto undo = [&](std::string& reason)
        {
            if (undone)
            {
                return;
            }
            std::string put_back_error;
            if (!staged.put_back(put_back_error))
            {
                reason += "; " + put_back_error;
            }
            for (const std::filesystem::path& page : created)
            {
                std::filesystem::path meta = page;
                meta += ".meta";
                if (!metas_before.contains(meta))
                {
                    std::filesystem::remove(meta, ignored);
                }
            }
            for (const held_lightmap& held : before)
            {
                held.component->set_lightmap(held.lightmap);
                held.component->set_lightmap_scale_offset(held.scale_offset);
            }
            for (const auto& [component, held] : volumes_before)
            {
                component->set_baked(held);
            }
            services->asset_database->scan();
            undone = true;
        };

        lighting_bake_result result;
        result.meshes = meshes.size();
        result.texels = texels.size();
        try
        {
            std::vector<std::shared_ptr<const lightmap_asset>> written;
            for (uint32_t page = 0; page < layout.lightmap_count; ++page)
            {
                const std::string reference = reference_of(file_of(page));
                written.push_back(load_lightmap(reference, services));
                if (written.back() == nullptr)
                {
                    error = "could not read " + reference + " back";
                    undo(error);
                    return std::nullopt;
                }
                result.lightmaps.push_back(reference);
            }
            std::vector<std::shared_ptr<const irradiance_volume_asset>> volume_assets;
            for (std::size_t volume = 0; volume < volumes.size(); ++volume)
            {
                const std::string reference = reference_of(volume_file_of(volume));
                volume_assets.push_back(load_irradiance_volume(reference, services));
                if (volume_assets.back() == nullptr)
                {
                    error = "could not read " + reference + " back";
                    undo(error);
                    return std::nullopt;
                }
                result.volumes.push_back(reference);
            }
            // The database learns the new files, so the scene names them by GUID
            // as well as by path.
            services->asset_database->scan();
            for (std::size_t i = 0; i < meshes.size(); ++i)
            {
                const assets::lightmap_chart& chart = layout.charts[i];
                meshes[i].component->set_lightmap(written[chart.lightmap]);
                meshes[i].component->set_lightmap_scale_offset(chart.scale_offset);
            }
            for (mesh_component* component : left_out)
            {
                component->set_lightmap(nullptr);
                component->set_lightmap_scale_offset(math::vec4{1.0f, 1.0f, 0.0f, 0.0f});
            }
            for (std::size_t i = 0; i < volumes.size(); ++i)
            {
                volumes[i].component->set_baked(volume_assets[i]);
            }
            for (irradiance_volume_component* component : volumes_left_out)
            {
                component->set_baked(nullptr);
            }
            if (!options.scene_file.empty() && !write_baked_lightmaps(scene, options.scene_file, error, false, touched))
            {
                undo(error);
                return std::nullopt;
            }
        }
        catch (const std::exception& failure)
        {
            error += (error.empty() ? "the bake failed: " : "; the bake failed: ") + std::string{failure.what()};
            undo(error);
            return std::nullopt;
        }

        // The bake is done: the files kept aside go, then the pages and
        // volumes of a larger earlier bake of the same name with their meta
        // files, and the database forgets them.
        staged.commit();
        const auto remove_from = [&](std::size_t first_stale, const auto& name_of)
        {
            for (std::size_t index = first_stale;; ++index)
            {
                const std::filesystem::path stale = directory / name_of(index);
                if (!std::filesystem::exists(stale, ignored))
                {
                    break;
                }
                std::filesystem::remove(stale, ignored);
                std::filesystem::path meta = stale;
                meta += ".meta";
                std::filesystem::remove(meta, ignored);
            }
        };
        remove_from(layout.lightmap_count, [&](std::size_t page) { return file_of(static_cast<uint32_t>(page)); });
        remove_from(volumes.size(), volume_file_of);
        services->asset_database->scan();
        result.cleared = left_out.size();
        result.volumes_cleared = volumes_left_out.size();
        result.probes = probe_count;
        LOG_INF("bake_lighting: wrote %zu lightmaps for %zu meshes and %zu irradiance volumes of %zu probes; %zu "
                "meshes and %zu volumes lost a file of an earlier bake",
                result.lightmaps.size(),
                result.meshes,
                result.volumes.size(),
                result.probes,
                result.cleared,
                result.volumes_cleared);
        return result;
    }

    lighting_bake_job::lighting_bake_job(scene& scene, const lighting_bake_options& options)
        : m_impl{std::make_unique<impl>()}
    {
        m_impl->bake_scene = &scene;
        m_impl->options = options;
    }

    lighting_bake_job::~lighting_bake_job() = default;

    std::unique_ptr<lighting_bake_job>
    lighting_bake_job::start(scene& scene, const lighting_bake_options& options, std::string& error)
    {
        assert((scene.services() == nullptr || scene.services()->renderer == nullptr ||
                !scene.services()->renderer->in_frame()) &&
               "lighting_bake_job::start must not run while the renderer records a frame");
        std::unique_ptr<lighting_bake_job> job{new lighting_bake_job{scene, options}};
        if (!job->prepare(error))
        {
            return nullptr;
        }
        return job;
    }

    lighting_bake_job::status lighting_bake_job::state() const noexcept
    {
        return m_impl->state;
    }

    float lighting_bake_job::fraction() const noexcept
    {
        return m_impl->fraction;
    }

    void lighting_bake_job::cancel() noexcept
    {
        impl& job = *m_impl;
        if (job.state != status::running)
        {
            return;
        }
        // The trace's buffers and the baker's pipelines go now, not at the
        // next step, so a tool that starts and cancels many bakes holds none
        // of them; the device frees them once no frame can still read them.
        job.running.reset();
        job.baker.reset();
        job.error = "the bake was stopped";
        job.state = status::failed;
    }

    const std::optional<lighting_bake_result>& lighting_bake_job::result() const noexcept
    {
        return m_impl->result;
    }

    const std::string& lighting_bake_job::error() const noexcept
    {
        return m_impl->error;
    }

    lighting_bake_job::status lighting_bake_job::step(std::chrono::steady_clock::duration budget)
    {
        impl& job = *m_impl;
        if (job.state != status::running)
        {
            return job.state;
        }
        assert((job.services->renderer == nullptr || !job.services->renderer->in_frame()) &&
               "lighting_bake_job::step must not run while the renderer records a frame");
        const auto fail = [&job](std::string reason)
        {
            job.error = std::move(reason);
            job.running.reset();
            job.state = status::failed;
            return job.state;
        };
        // The phases' texels and their share of the progress: the lightmaps'
        // light, the probes' light, then the probes' distances.
        const std::array<const std::vector<assets::lightmap_texel>*, 3> phase_texels{
            &job.texels, &job.probe_texels, &job.probe_texels};
        const std::array<float, 4> phase_start{0.0f, job.lightmap_share, job.lightmap_share + job.light_share, 1.0f};
        // A step runs at least one dispatch, whatever its budget, so every
        // step but the last, which writes, moves the trace on.
        const auto deadline = std::chrono::steady_clock::now() + budget;
        bool dispatched = false;
        do
        {
            if (job.phase == phase_texels.size())
            {
                std::string reason;
                try
                {
                    job.result = finish(reason);
                }
                catch (const std::exception& failure)
                {
                    reason = std::string{"the bake failed: "} + failure.what();
                }
                if (!job.result.has_value())
                {
                    return fail(std::move(reason));
                }
                job.fraction = 1.0f;
                job.state = status::finished;
                return job.state;
            }
            std::string reason;
            if (job.running == nullptr)
            {
                const std::vector<assets::lightmap_texel>& texels = *phase_texels[job.phase];
                if (texels.empty())
                {
                    ++job.phase;
                    continue;
                }
                job.running = job.baker->begin_trace(
                    job.triangles, job.lights, texels, job.phase == 2 ? job.measure : job.trace, reason);
                if (job.running == nullptr)
                {
                    return fail(std::move(reason));
                }
            }
            if (!job.running->done())
            {
                if (!job.running->step(reason))
                {
                    return fail(std::move(reason));
                }
                dispatched = true;
                job.fraction = phase_start[job.phase] +
                               (phase_start[job.phase + 1] - phase_start[job.phase]) * job.running->fraction();
                if (job.progress && !job.progress(job.fraction))
                {
                    return fail("the bake was stopped");
                }
                continue;
            }
            std::optional<std::vector<math::vec3>> traced = job.running->finish(reason);
            job.running.reset();
            if (!traced.has_value())
            {
                return fail(std::move(reason));
            }
            if (job.phase == 0)
            {
                job.light = std::move(traced);
            }
            else if (job.phase == 1)
            {
                job.probe_light = std::move(*traced);
            }
            else
            {
                job.probe_distances = std::move(*traced);
            }
            ++job.phase;
        } while (!dispatched || std::chrono::steady_clock::now() < deadline);
        return job.state;
    }

    std::optional<lighting_bake_result>
    bake_lighting(scene& scene, const lighting_bake_options& options, std::string& error)
    {
        const std::unique_ptr<lighting_bake_job> job = lighting_bake_job::start(scene, options, error);
        if (job == nullptr)
        {
            return std::nullopt;
        }
        while (job->step(std::chrono::hours{1}) == lighting_bake_job::status::running)
        {
        }
        if (job->state() == lighting_bake_job::status::failed)
        {
            error = job->error();
            return std::nullopt;
        }
        return job->result();
    }

    bool write_baked_lightmaps(scene& scene,
                               const std::filesystem::path& file,
                               std::string& error,
                               bool check_only,
                               std::span<const node* const> touched)
    {
        if (!scene.held_back_objects().empty())
        {
            error = held_back_refusal(scene);
            return false;
        }
        std::vector<std::byte> bytes;
        if (!core::os::read_file(file, bytes, &error))
        {
            error = "could not read " + core::os::path_to_utf8(file) + ": " + error;
            return false;
        }
        // A split scene's object files, joined, are what the bake patches;
        // they are written back split, each only where its text changes.
        const bool split =
            assets::is_split_scene(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
        nlohmann::ordered_json original;
        if (split)
        {
            std::optional<scene_document> joined = scene_document::read(file, &error);
            if (!joined.has_value())
            {
                error = "could not read " + core::os::path_to_utf8(file) + ": " + error;
                return false;
            }
            original = nlohmann::ordered_json::parse(joined->to_string(), nullptr, false);
        }
        else
        {
            original = nlohmann::ordered_json::parse(reinterpret_cast<const char*>(bytes.data()),
                                                     reinterpret_cast<const char*>(bytes.data() + bytes.size()),
                                                     nullptr,
                                                     false);
        }
        nlohmann::ordered_json live = nlohmann::ordered_json::parse(save_scene(scene).to_string(), nullptr, false);
        if (original.is_discarded() || live.is_discarded())
        {
            error = core::os::path_to_utf8(file) + " is not a scene document";
            return false;
        }
        // The values come from each node's mesh and volume as they are,
        // written as a save writes them; the save itself only numbers the
        // nodes, since it can leave a component's fields out (a mesh whose
        // material it cannot describe is saved as a placeholder).
        std::map<const node*, const mesh_component*> mesh_of_node;
        scene.each<mesh_component>([&](node& owner, mesh_component& component)
                                   { mesh_of_node.emplace(&owner, &component); });
        std::map<const node*, const irradiance_volume_component*> volume_of_node;
        scene.each<irradiance_volume_component>([&](node& owner, irradiance_volume_component& component)
                                                { volume_of_node.emplace(&owner, &component); });
        std::vector<const node*> targets(touched.begin(), touched.end());
        if (targets.empty())
        {
            std::set<const node*> all;
            for (const auto& [owner, component] : mesh_of_node)
            {
                all.insert(owner);
            }
            for (const auto& [owner, component] : volume_of_node)
            {
                all.insert(owner);
            }
            for (const node* owner : all)
            {
                if (node_path(*owner, scene.root).has_value())
                {
                    targets.push_back(owner);
                }
            }
        }
        const engine_services* services = scene.services();
        const assets::asset_database* database = services != nullptr ? services->asset_database : nullptr;
        std::map<std::string, nlohmann::ordered_json*> in_file = entries_by_path(original);
        const std::map<std::string, nlohmann::ordered_json*> saved = entries_by_path(live);
        for (const node* target : targets)
        {
            // A node the bake changes that a save leaves out would be missed.
            const std::optional<std::string> path = node_path(*target, scene.root);
            if (!path.has_value() || !saved.contains(*path))
            {
                error = "node '" + std::string{target->name().view()} + "' is not in a save of its scene, so " +
                        core::os::path_to_utf8(file) + " cannot take its lightmap";
                return false;
            }
            const auto entry = in_file.find(*path);
            const auto mesh = mesh_of_node.find(target);
            if (mesh != mesh_of_node.end())
            {
                nlohmann::ordered_json* fields =
                    fields_of(entry != in_file.end() ? component_of(*entry->second, "mesh") : nullptr);
                if (fields == nullptr)
                {
                    error = "the mesh of node " + *path + " has no match in " + core::os::path_to_utf8(file);
                    return false;
                }
                if (!check_only)
                {
                    const std::shared_ptr<const lightmap_asset>& held = mesh->second->lightmap();
                    (*fields)["lightmap"] = held != nullptr ? encoded_reference(held->path, database) : "";
                    const math::vec4& scale_offset = mesh->second->lightmap_scale_offset();
                    (*fields)["lightmap_scale_offset"] =
                        nlohmann::ordered_json::array({scale_offset.x, scale_offset.y, scale_offset.z, scale_offset.w});
                }
            }
            const auto volume = volume_of_node.find(target);
            if (volume != volume_of_node.end())
            {
                nlohmann::ordered_json* fields =
                    fields_of(entry != in_file.end() ? component_of(*entry->second, "irradiance_volume") : nullptr);
                if (fields == nullptr)
                {
                    error =
                        "the irradiance volume of node " + *path + " has no match in " + core::os::path_to_utf8(file);
                    return false;
                }
                if (!check_only)
                {
                    const std::shared_ptr<const irradiance_volume_asset>& held = volume->second->baked();
                    (*fields)["baked"] = held != nullptr ? encoded_reference(held->path, database) : "";
                }
            }
        }
        if (check_only)
        {
            return true;
        }
        // Through the scene document, so the file keeps the format a save
        // writes, and beside the file then moved over it, so a failed write
        // leaves the scene as it was.
        std::optional<scene_document> document = scene_document::parse(original.dump(), &error);
        if (!document.has_value())
        {
            return false;
        }
        if (split)
        {
            return write_scene_file(*document, file, scene_layout::split, &error);
        }
        const std::string text = document->to_string();
        std::filesystem::path fresh = file;
        fresh += ".new";
        std::error_code ignored;
        if (!core::os::write_file(fresh, text.data(), text.size(), &error))
        {
            error = "could not write " + core::os::path_to_utf8(fresh) + ": " + error;
            // A write that failed part way leaves what it wrote.
            if (std::filesystem::is_regular_file(fresh, ignored))
            {
                std::filesystem::remove(fresh, ignored);
            }
            return false;
        }
        std::error_code moved;
        std::filesystem::rename(fresh, file, moved);
        if (moved)
        {
            error = "could not replace " + core::os::path_to_utf8(file) + ": " + moved.message();
            std::filesystem::remove(fresh, ignored);
            return false;
        }
        return true;
    }

    model_index::model_index(const assets::asset_database& database)
    {
        for (const assets::asset_record& record : database.records())
        {
            if (record.importer == "model")
            {
                m_by_key.emplace(core::default_vfs().canonical_key(core::os::utf8_path(record.path)), &record);
            }
        }
    }

    const assets::asset_record* model_index::find(std::string_view mesh_key) const
    {
        constexpr std::string_view scheme = "gltf:";
        if (!mesh_key.starts_with(scheme))
        {
            return nullptr;
        }
        const std::size_t hash = mesh_key.rfind('#');
        const std::string file{
            mesh_key.substr(scheme.size(), (hash == std::string_view::npos ? mesh_key.size() : hash) - scheme.size())};
        const auto found = m_by_key.find(file);
        return found != m_by_key.end() ? found->second : nullptr;
    }
} // namespace runtime
