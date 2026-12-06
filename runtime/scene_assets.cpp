// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/scene_assets.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/cache_key.hpp>
#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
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
            standard_material_description description;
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
            color(description.base_color);
            number(description.metalness);
            number(description.roughness);
            color(description.emissive);
            number(description.emissive_intensity);
            number(description.occlusion_strength);
            number(description.ibl_intensity);
            number(description.tangents);
            number(description.skinned);
            text(description.albedo_map);
            text(description.normal_map);
            text(description.metalness_map);
            text(description.roughness_map);
            text(description.occlusion_map);
            text(description.orm_map);
            text(description.emissive_map);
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
                                .ibl_intensity = description.ibl_intensity});
            target.set_tangents(description.tangents);
            target.set_skinned(description.skinned);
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
            return made;
        }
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
        material_library& materials = library();
        const std::string key = description_key(description);
        if (auto found = materials.by_key.find(key); found != materials.by_key.end())
        {
            if (auto live = found->second.instance.lock())
            {
                return live;
            }
        }

        PROFILE_SCOPE("material: build standard");
        rendering_engine::material* raw = build(renderer, cache, description).release();
        // The deleter forgets the description before the material goes, so
        // a later material at the same address is never mistaken for it.
        std::shared_ptr<rendering_engine::material> shared{raw,
                                                           [](rendering_engine::material* doomed)
                                                           {
                                                               forget(doomed);
                                                               delete doomed;
                                                           }};
        materials.by_key[key] = material_entry{shared, description};
        materials.key_of[raw] = key;
        return shared;
    }

    const standard_material_description* find_material_description(const rendering_engine::material& material)
    {
        material_library& materials = library();
        auto key = materials.key_of.find(&material);
        if (key == materials.key_of.end())
        {
            return nullptr;
        }
        auto entry = materials.by_key.find(key->second);
        return entry != materials.by_key.end() ? &entry->second.description : nullptr;
    }
} // namespace runtime
