// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/scene_assets.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>

#include <assets/asset_database.hpp>
#include <assets/cache_key.hpp>
#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/material_graph.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material_graph_template.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/scene_serializer.hpp>

namespace runtime
{
    namespace
    {
        constexpr std::string_view k_gltf_prefix = "gltf:";

        std::map<std::string, mesh_resolver, std::less<>>& mesh_resolvers()
        {
            static std::map<std::string, mesh_resolver, std::less<>> resolvers;
            return resolvers;
        }

        // Splits "gltf:<file>#<fragment>"; false for anything else.
        bool split_gltf(const std::string& text, std::string& file, std::string& fragment)
        {
            if (!text.starts_with(k_gltf_prefix))
            {
                return false;
            }
            const std::size_t hash = text.rfind('#');
            if (hash == std::string::npos || hash <= k_gltf_prefix.size())
            {
                return false;
            }
            file = text.substr(k_gltf_prefix.size(), hash - k_gltf_prefix.size());
            fragment = text.substr(hash + 1);
            return true;
        }

        std::shared_ptr<rendering_engine::mesh_asset>
        resolve_gltf(rendering_engine::asset_cache& cache, const std::string& file, const std::string& fragment)
        {
            const std::filesystem::path path = core::os::utf8_path(file);
            const std::string key =
                std::string{k_gltf_prefix} + core::default_vfs().canonical_key(path) + "#" + fragment;
            if (auto live = cache.find_mesh(key))
            {
                return live;
            }

            // Import the model; its meshes land in the cache under their keys.
            // It is held for the rest of the scene load, so the document's
            // other meshes from this file resolve from this one import.
            std::shared_ptr<rendering_engine::gltf_model> model;
            try
            {
                model = std::make_shared<rendering_engine::gltf_model>(cache.load_gltf(path));
            }
            catch (const std::exception& error)
            {
                LOG_WRN("scene assets: could not import %s: %s", file.c_str(), error.what());
                return nullptr;
            }
            keep_alive_while_loading(model);
            return cache.find_mesh(key);
        }

        struct material_entry
        {
            std::weak_ptr<rendering_engine::material> instance;
            std::variant<standard_material_description, graph_material_description> description;
        };

        struct material_library
        {
            std::unordered_map<std::string, material_entry> by_key;
            std::unordered_map<const rendering_engine::material*, std::string> key_of;
        };

        material_library& library()
        {
            static material_library instance;
            return instance;
        }

        // Drops a dying material's entries; called from its deleter.
        void forget(const rendering_engine::material* doomed)
        {
            material_library& materials = library();
            auto key = materials.key_of.find(doomed);
            if (key == materials.key_of.end())
            {
                return;
            }
            auto entry = materials.by_key.find(key->second);
            if (entry != materials.by_key.end() && entry->second.instance.expired())
            {
                materials.by_key.erase(entry);
            }
            materials.key_of.erase(key);
        }

        // The identity two descriptions share exactly when they describe the
        // same material.
        std::string description_key(const standard_material_description& description)
        {
            using assets::cache_key_number;
            std::string key = "standard";
            auto number = [&key](auto value)
            {
                key += '|';
                key += cache_key_number(value);
            };
            auto text = [&key](const std::string& value)
            {
                key += '|';
                key += std::to_string(value.size());
                key += ':';
                key += value;
            };
            auto color = [&number](const core::math::vec4& value)
            {
                number(value.x);
                number(value.y);
                number(value.z);
                number(value.w);
            };

            const rendering_engine::material_params& params = description.params;
            number(params.transparent);
            number(params.opacity);
            number(params.double_sided);
            number(static_cast<int>(params.blending));
            number(params.wireframe);
            number(params.depth_test);
            number(params.depth_write);
            number(params.fog);
            number(params.order_independent);
            number(static_cast<int>(params.translucent_shadow));
            color(description.base_color);
            number(description.metalness);
            number(description.roughness);
            color(description.emissive);
            number(description.emissive_intensity);
            number(description.occlusion_strength);
            number(description.ibl_intensity);
            number(description.ior);
            number(description.specular_factor);
            number(description.specular_color.x);
            number(description.specular_color.y);
            number(description.specular_color.z);
            number(description.clearcoat_factor);
            number(description.clearcoat_roughness);
            number(description.sheen_color.x);
            number(description.sheen_color.y);
            number(description.sheen_color.z);
            number(description.sheen_roughness);
            number(description.anisotropy_strength);
            number(description.anisotropy_rotation);
            number(description.subsurface_color.x);
            number(description.subsurface_color.y);
            number(description.subsurface_color.z);
            number(description.subsurface_radius);
            number(description.transmission_factor);
            number(description.thickness);
            number(description.attenuation_distance);
            number(description.attenuation_color.x);
            number(description.attenuation_color.y);
            number(description.attenuation_color.z);
            number(description.diffuse_transmission_factor);
            number(description.diffuse_transmission_color.x);
            number(description.diffuse_transmission_color.y);
            number(description.diffuse_transmission_color.z);
            number(description.tangents);
            number(description.skinned);
            number(description.instanced);
            text(description.albedo_map);
            text(description.normal_map);
            text(description.metalness_map);
            text(description.roughness_map);
            text(description.occlusion_map);
            text(description.orm_map);
            text(description.emissive_map);
            text(description.specular_map);
            text(description.specular_color_map);
            text(description.clearcoat_map);
            text(description.clearcoat_roughness_map);
            text(description.clearcoat_normal_map);
            text(description.sheen_color_map);
            text(description.sheen_roughness_map);
            text(description.anisotropy_map);
            text(description.transmission_map);
            text(description.thickness_map);
            text(description.diffuse_transmission_map);
            text(description.diffuse_transmission_color_map);
            return key;
        }

        uint8_t to_channel(float value)
        {
            if (!std::isfinite(value))
            {
                return 0;
            }
            return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        }

        assets::color to_color(const core::math::vec4& value)
        {
            return assets::color{to_channel(value.x), to_channel(value.y), to_channel(value.z), to_channel(value.w)};
        }

        // Hands @p bind the map at @p path: the shared texture @p cache
        // loads in @p space (the cooked file in cooked content) when there is
        // a cache, else the decoded image. A map that does not load is left
        // unbound (the description keeps its path).
        template<typename Bind>
        void bind_map(rendering_engine::asset_cache* cache,
                      const std::string& path,
                      const char* slot,
                      assets::color_space space,
                      Bind bind)
        {
            if (path.empty())
            {
                return;
            }
            try
            {
                if (cache != nullptr)
                {
                    bind(cache->load_texture(core::os::utf8_path(path), space));
                }
                else
                {
                    bind(assets::image{path});
                }
            }
            catch (const std::exception& error)
            {
                LOG_WRN("scene assets: the %s map '%s' could not be loaded (%s); left unbound",
                        slot,
                        path.c_str(),
                        error.what());
            }
        }

        std::unique_ptr<rendering_engine::standard_material> build(rendering_engine::renderer& renderer,
                                                                   rendering_engine::asset_cache* cache,
                                                                   const standard_material_description& description)
        {
            constexpr assets::color_space srgb = assets::color_space::srgb;
            constexpr assets::color_space linear = assets::color_space::linear;
            std::unique_ptr<rendering_engine::standard_material> made = renderer.create_standard_material();
            rendering_engine::standard_material& target = *made;
            target.set_params(description.params);
            target.set_surface({.base_color = to_color(description.base_color),
                                .metalness = description.metalness,
                                .roughness = description.roughness,
                                .emissive = to_color(description.emissive),
                                .emissive_intensity = description.emissive_intensity,
                                .occlusion_strength = description.occlusion_strength,
                                .ibl_intensity = description.ibl_intensity,
                                .ior = description.ior,
                                .specular_factor = description.specular_factor,
                                .specular_color = description.specular_color,
                                .clearcoat_factor = description.clearcoat_factor,
                                .clearcoat_roughness = description.clearcoat_roughness,
                                .sheen_color = description.sheen_color,
                                .sheen_roughness = description.sheen_roughness,
                                .anisotropy_strength = description.anisotropy_strength,
                                .anisotropy_rotation = description.anisotropy_rotation,
                                .subsurface_color = description.subsurface_color,
                                .subsurface_radius = description.subsurface_radius,
                                .transmission_factor = description.transmission_factor,
                                .thickness = description.thickness,
                                .attenuation_distance = description.attenuation_distance,
                                .attenuation_color = description.attenuation_color,
                                .diffuse_transmission_factor = description.diffuse_transmission_factor,
                                .diffuse_transmission_color = description.diffuse_transmission_color});
            target.set_tangents(description.tangents);
            target.set_skinned(description.skinned);
            target.set_instanced(description.instanced);
            // Each binder takes an image or a shared texture, whichever bind_map hands it.
            bind_map(cache,
                     description.albedo_map,
                     "albedo",
                     srgb,
                     [&target](auto&& map) { target.set_albedo_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.normal_map,
                     "normal",
                     linear,
                     [&target](auto&& map) { target.set_normal_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.metalness_map,
                     "metalness",
                     linear,
                     [&target](auto&& map) { target.set_metalness_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.roughness_map,
                     "roughness",
                     linear,
                     [&target](auto&& map) { target.set_roughness_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.occlusion_map,
                     "occlusion",
                     linear,
                     [&target](auto&& map) { target.set_occlusion_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.orm_map,
                     "orm",
                     linear,
                     [&target](auto&& map) { target.set_orm_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.emissive_map,
                     "emissive",
                     srgb,
                     [&target](auto&& map) { target.set_emissive_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.specular_map,
                     "specular",
                     linear,
                     [&target](auto&& map) { target.set_specular_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.specular_color_map,
                     "specular colour",
                     srgb,
                     [&target](auto&& map) { target.set_specular_color_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.clearcoat_map,
                     "clear coat",
                     linear,
                     [&target](auto&& map) { target.set_clearcoat_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.clearcoat_roughness_map,
                     "clear coat roughness",
                     linear,
                     [&target](auto&& map) { target.set_clearcoat_roughness_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.clearcoat_normal_map,
                     "clear coat normal",
                     linear,
                     [&target](auto&& map) { target.set_clearcoat_normal_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.sheen_color_map,
                     "sheen colour",
                     srgb,
                     [&target](auto&& map) { target.set_sheen_color_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.sheen_roughness_map,
                     "sheen roughness",
                     linear,
                     [&target](auto&& map) { target.set_sheen_roughness_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.anisotropy_map,
                     "anisotropy",
                     linear,
                     [&target](auto&& map) { target.set_anisotropy_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.transmission_map,
                     "transmission",
                     linear,
                     [&target](auto&& map) { target.set_transmission_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.thickness_map,
                     "thickness",
                     linear,
                     [&target](auto&& map) { target.set_thickness_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.diffuse_transmission_map,
                     "diffuse transmission",
                     linear,
                     [&target](auto&& map) { target.set_diffuse_transmission_map(std::forward<decltype(map)>(map)); });
            bind_map(cache,
                     description.diffuse_transmission_color_map,
                     "diffuse transmission colour",
                     srgb,
                     [&target](auto&& map)
                     { target.set_diffuse_transmission_color_map(std::forward<decltype(map)>(map)); });
            return made;
        }

        // Whether @p name is one of the declarations the generator adds to
        // every graph for the environment, which the renderer binds.
        bool environment_declaration(std::string_view name)
        {
            namespace names = assets::material_graph_environment;
            return name == names::parameter || name == names::irradiance || name == names::prefiltered ||
                   name == names::brdf_table;
        }

        // The value @p description gives the parameter @p parameter: its own, or the graph's default.
        core::math::vec4 parameter_value(const graph_material_description& description,
                                         const assets::material_graph_parameter& parameter)
        {
            if (const auto found = description.parameters.find(parameter.name); found != description.parameters.end())
            {
                return found->second;
            }
            const std::array<float, 4>& value = parameter.default_value;
            return core::math::vec4{value[0], value[1], value[2], value[3]};
        }

        // The identity two graph descriptions share exactly when they
        // describe the same instance: every declaration at the value it
        // takes, its own or the graph's default.
        std::string description_key(const graph_material_description& description)
        {
            using assets::cache_key_number;
            std::string key = "graph";
            auto number = [&key](auto value)
            {
                key += '|';
                key += cache_key_number(value);
            };
            auto text = [&key](std::string_view value)
            {
                key += '|';
                key += std::to_string(value.size());
                key += ':';
                key += value;
            };
            text(description.graph);
            const rendering_engine::material_params& params = description.params;
            number(params.transparent);
            number(params.double_sided);
            number(static_cast<int>(params.blending));
            number(params.wireframe);
            number(params.depth_test);
            number(params.depth_write);
            number(params.fog);
            number(params.order_independent);
            number(static_cast<int>(params.translucent_shadow));
            number(description.alpha_test);
            number(description.tangents);
            if (description.declarations == nullptr)
            {
                return key;
            }
            for (const assets::material_graph_parameter& parameter : description.declarations->parameters)
            {
                const core::math::vec4 value = parameter_value(description, parameter);
                text(parameter.name);
                number(value.x);
                number(value.y);
                number(value.z);
                number(value.w);
            }
            for (const assets::material_graph_texture& slot : description.declarations->textures)
            {
                const auto found = description.textures.find(slot.name);
                text(slot.name);
                text(found != description.textures.end() ? found->second : std::string{});
            }
            for (const std::string& keyword : description.declarations->keywords)
            {
                const auto found = description.keywords.find(keyword);
                text(keyword);
                number(found != description.keywords.end() && found->second);
            }
            return key;
        }

        // The colour space the texture at @p path decodes in: its meta's, or sRGB.
        assets::color_space texture_color_space(const assets::asset_database* database, const std::string& path)
        {
            const assets::asset_record* record = database != nullptr ? database->find(path) : nullptr;
            if (record != nullptr && record->settings.is_object() &&
                record->settings.value("color_space", std::string{"srgb"}) == "linear")
            {
                return assets::color_space::linear;
            }
            return assets::color_space::srgb;
        }

        std::unique_ptr<rendering_engine::material> build(rendering_engine::renderer& renderer,
                                                          rendering_engine::asset_cache* cache,
                                                          const assets::asset_database* database,
                                                          const graph_material_description& description)
        {
            rendering_engine::material_library& materials = renderer.materials();
            std::string error;
            const std::shared_ptr<rendering_engine::material_template> graph_template =
                register_material_graph(materials, description.graph, nullptr, error);
            if (graph_template == nullptr)
            {
                LOG_WRN("scene assets: %s", error.c_str());
                return nullptr;
            }
            std::unique_ptr<rendering_engine::material> made = materials.create_material(graph_template->name());
            if (made == nullptr || description.declarations == nullptr)
            {
                return made;
            }
            rendering_engine::material& target = *made;
            const std::string& name = graph_template->name();
            target.set_params(description.params);
            (void)target.set_keyword("HAS_TANGENTS", description.tangents);
            (void)target.set_keyword("ALPHA_TEST", description.alpha_test);
            for (const assets::material_graph_parameter& parameter : description.declarations->parameters)
            {
                if (environment_declaration(parameter.name) || !description.parameters.contains(parameter.name))
                {
                    continue;
                }
                const core::math::vec4 value = parameter_value(description, parameter);
                bool written = false;
                switch (parameter.components)
                {
                case 1:
                    written = target.set_float(parameter.name, value.x);
                    break;
                case 2:
                    written = target.set_vector(parameter.name, core::math::vec2{value.x, value.y});
                    break;
                case 3:
                    written = target.set_vector(parameter.name, core::math::vec3{value.x, value.y, value.z});
                    break;
                default:
                    written = target.set_vector(parameter.name, value);
                    break;
                }
                if (!written)
                {
                    LOG_WRN("scene assets: the material template '%s' has no parameter '%s' of the graph '%s' "
                            "(it was registered from an earlier version of the graph); left at its default",
                            name.c_str(),
                            parameter.name.c_str(),
                            description.graph.c_str());
                }
            }
            for (const auto& [slot, path] : description.textures)
            {
                if (path.empty())
                {
                    continue;
                }
                if (cache == nullptr)
                {
                    LOG_WRN("scene assets: no asset cache to load the texture '%s' of the material graph '%s' with; "
                            "left unbound",
                            path.c_str(),
                            description.graph.c_str());
                    continue;
                }
                try
                {
                    if (!target.set_texture(
                            slot, cache->load_texture(core::os::utf8_path(path), texture_color_space(database, path))))
                    {
                        LOG_WRN("scene assets: the material template '%s' has no texture slot '%s'; left unbound",
                                name.c_str(),
                                slot.c_str());
                    }
                }
                catch (const std::exception& problem)
                {
                    LOG_WRN("scene assets: the texture '%s' of the material graph '%s' could not be loaded (%s); left "
                            "unbound",
                            path.c_str(),
                            description.graph.c_str(),
                            problem.what());
                }
            }
            for (const auto& [keyword, enabled] : description.keywords)
            {
                if (!target.set_keyword(keyword, enabled))
                {
                    LOG_WRN("scene assets: the material template '%s' has no keyword '%s'; ignored",
                            name.c_str(),
                            keyword.c_str());
                }
            }
            return made;
        }

        // Shares the material @p raw, built from @p description under @p key,
        // until its last holder lets go.
        template<typename Description>
        std::shared_ptr<rendering_engine::material>
        keep(rendering_engine::material* raw, const std::string& key, const Description& description)
        {
            // The deleter forgets the description before the material goes, so
            // a later material at the same address is never mistaken for it.
            std::shared_ptr<rendering_engine::material> shared{raw,
                                                               [](rendering_engine::material* doomed)
                                                               {
                                                                   forget(doomed);
                                                                   delete doomed;
                                                               }};
            material_library& materials = library();
            materials.by_key[key] = material_entry{shared, description};
            materials.key_of[raw] = key;
            return shared;
        }

        // The live material shared under @p key, or null.
        std::shared_ptr<rendering_engine::material> find_live(const std::string& key)
        {
            material_library& materials = library();
            if (auto found = materials.by_key.find(key); found != materials.by_key.end())
            {
                return found->second.instance.lock();
            }
            return nullptr;
        }

        // The description @p material was built from, when it is a @p Description.
        template<typename Description>
        const Description* find_description(const rendering_engine::material& material)
        {
            material_library& materials = library();
            auto key = materials.key_of.find(&material);
            if (key == materials.key_of.end())
            {
                return nullptr;
            }
            auto entry = materials.by_key.find(key->second);
            return entry != materials.by_key.end() ? std::get_if<Description>(&entry->second.description) : nullptr;
        }

        // A graph's declarations kept for the text they were generated from.
        struct generated_graph
        {
            std::string text;
            std::shared_ptr<const assets::material_graph_shader> shader;
        };
    } // namespace

    std::string file_reference(const std::string& canonical_key)
    {
        const std::optional<std::string> relative =
            core::default_vfs().virtual_path(core::os::utf8_path(canonical_key));
        return relative.has_value() ? *relative : canonical_key;
    }

    std::string_view referenced_file(std::string_view reference)
    {
        if (reference.starts_with(k_gltf_prefix))
        {
            const std::size_t hash = reference.rfind('#');
            if (hash != std::string_view::npos && hash > k_gltf_prefix.size())
            {
                return reference.substr(k_gltf_prefix.size(), hash - k_gltf_prefix.size());
            }
        }
        return reference;
    }

    std::optional<core::guid> referenced_guid(const assets::asset_database& database, std::string_view reference)
    {
        return database.guid_of(referenced_file(reference));
    }

    std::string
    retarget_reference(const assets::asset_database& database, std::string_view reference, const core::guid& id)
    {
        const std::optional<std::string> path = database.path_of(id);
        if (!path.has_value())
        {
            return std::string{reference};
        }
        const std::string_view file = referenced_file(reference);
        const std::size_t offset = static_cast<std::size_t>(file.data() - reference.data());
        std::string result{reference.substr(0, offset)};
        result += *path;
        result += reference.substr(offset + file.size());
        return result;
    }

    std::string mesh_reference(const rendering_engine::mesh_asset& mesh)
    {
        std::string file;
        std::string fragment;
        if (!split_gltf(mesh.key, file, fragment))
        {
            return mesh.key;
        }
        return std::string{k_gltf_prefix} + file_reference(file) + "#" + fragment;
    }

    std::shared_ptr<rendering_engine::mesh_asset> resolve_mesh_reference(rendering_engine::asset_cache& cache,
                                                                         const std::string& reference)
    {
        if (reference.empty())
        {
            return nullptr;
        }

        std::string file;
        std::string fragment;
        if (split_gltf(reference, file, fragment))
        {
            std::shared_ptr<rendering_engine::mesh_asset> mesh = resolve_gltf(cache, file, fragment);
            if (mesh == nullptr)
            {
                LOG_WRN("scene assets: mesh '%s' could not be found in its model", reference.c_str());
            }
            return mesh;
        }

        if (auto live = cache.find_mesh(reference))
        {
            return live;
        }
        const mesh_resolver* best = nullptr;
        std::size_t best_length = 0;
        for (const auto& [prefix, resolver] : mesh_resolvers())
        {
            if (reference.starts_with(prefix) && prefix.size() >= best_length)
            {
                best = &resolver;
                best_length = prefix.size();
            }
        }
        if (best != nullptr && *best)
        {
            if (auto rebuilt = (*best)(reference))
            {
                return rebuilt;
            }
        }
        if (std::optional<assets::mesh_data> generated = assets::mesh_generators::generate_from_cache_key(reference))
        {
            return cache.get_or_create_mesh(reference, [&generated] { return std::move(*generated); });
        }
        LOG_WRN("scene assets: mesh '%s' is not in the asset cache and no resolver can rebuild it", reference.c_str());
        return nullptr;
    }

    void register_mesh_resolver(std::string prefix, mesh_resolver resolver)
    {
        mesh_resolvers()[std::move(prefix)] = std::move(resolver);
    }

    std::shared_ptr<rendering_engine::material>
    acquire_standard_material(rendering_engine::renderer& renderer,
                              const standard_material_description& description,
                              rendering_engine::asset_cache* cache)
    {
        const std::string key = description_key(description);
        if (std::shared_ptr<rendering_engine::material> live = find_live(key))
        {
            return live;
        }
        PROFILE_SCOPE("material: build standard");
        return keep(build(renderer, cache, description).release(), key, description);
    }

    const standard_material_description* find_material_description(const rendering_engine::material& material)
    {
        return find_description<standard_material_description>(material);
    }

    std::string material_graph_reference(std::string_view reference)
    {
        const std::string_view directory = rendering_engine::gpu::shader_library::asset_directory;
        if (!reference.starts_with(directory) || !reference.ends_with(assets::material_graph_extension))
        {
            return {};
        }
        const std::string path = rendering_engine::material_graph_path(reference.substr(directory.size()));
        return path.empty() ? std::string{} : std::string{directory} + path;
    }

    std::shared_ptr<const assets::material_graph_shader> load_material_graph(std::string_view reference)
    {
        const std::string path = material_graph_reference(reference);
        if (path.empty())
        {
            LOG_WRN("scene assets: '%s' is not a material graph under the content's shaders/ "
                    "(shaders/<path>.matgraph.json)",
                    std::string{reference}.c_str());
            return nullptr;
        }
        std::string text;
        std::string error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
        {
            LOG_WRN("scene assets: the material graph '%s' could not be read: %s", path.c_str(), error.c_str());
            return nullptr;
        }
        static std::unordered_map<std::string, generated_graph> generated;
        generated_graph& kept = generated[path];
        if (kept.shader != nullptr && kept.text == text)
        {
            return kept.shader;
        }
        const std::string_view label =
            std::string_view{path}.substr(rendering_engine::gpu::shader_library::asset_directory.size());
        std::optional<assets::material_graph_shader> shader = assets::generate_material_graph(text, label, error);
        if (!shader.has_value())
        {
            LOG_WRN("scene assets: the material graph '%s' does not generate: %s", path.c_str(), error.c_str());
            generated.erase(path);
            return nullptr;
        }
        kept.text = std::move(text);
        kept.shader = std::make_shared<const assets::material_graph_shader>(std::move(*shader));
        return kept.shader;
    }

    std::shared_ptr<rendering_engine::material_template>
    register_material_graph(rendering_engine::material_library& materials,
                            std::string_view reference,
                            const assets::asset_database* database,
                            std::string& error)
    {
        std::string named{reference};
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const std::optional<std::string> path =
                database != nullptr ? database->path_of(*id) : std::optional<std::string>{};
            if (!path.has_value())
            {
                error = "there is no material graph with the GUID " + named;
                return nullptr;
            }
            named = *path;
        }
        const std::string path = material_graph_reference(named);
        if (path.empty())
        {
            error =
                "'" + named + "' is not a material graph under the content's shaders/ (shaders/<path>.matgraph.json)";
            return nullptr;
        }
        if (!core::default_vfs().exists(core::os::utf8_path(path)))
        {
            error = "there is no material graph '" + path + "'";
            return nullptr;
        }
        std::shared_ptr<rendering_engine::material_template> registered = materials.register_graph(
            std::string_view{path}.substr(rendering_engine::gpu::shader_library::asset_directory.size()));
        if (registered == nullptr)
        {
            error = "the template of the material graph '" + path + "' did not register (the log says why)";
        }
        return registered;
    }

    bool set_material_graph(graph_material_description& description, std::string_view reference)
    {
        std::shared_ptr<const assets::material_graph_shader> declarations = load_material_graph(reference);
        if (declarations == nullptr)
        {
            return false;
        }
        description.graph = material_graph_reference(reference);
        description.alpha_test = declarations->alpha_test;
        description.declarations = std::move(declarations);
        return true;
    }

    std::shared_ptr<rendering_engine::material> acquire_graph_material(rendering_engine::renderer& renderer,
                                                                       const graph_material_description& description,
                                                                       rendering_engine::asset_cache* cache,
                                                                       const assets::asset_database* database)
    {
        const std::string key = description_key(description);
        if (std::shared_ptr<rendering_engine::material> live = find_live(key))
        {
            return live;
        }
        std::unique_ptr<rendering_engine::material> made = build(renderer, cache, database, description);
        if (made == nullptr)
        {
            return nullptr;
        }
        return keep(made.release(), key, description);
    }

    const graph_material_description* find_graph_material_description(const rendering_engine::material& material)
    {
        return find_description<graph_material_description>(material);
    }
} // namespace runtime
