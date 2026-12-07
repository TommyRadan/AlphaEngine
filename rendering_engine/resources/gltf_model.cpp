// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/gltf_model.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#include <assets/color.hpp>
#include <assets/texture_sampler.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // glTF factors are linear floats in [0, 1]; standard_material takes
        // 8-bit colours it divides by 255 without any sRGB decode, so a
        // straight quantisation preserves the value.
        uint8_t quantize(float value)
        {
            return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        }

        assets::color to_color(const core::math::vec4& factor)
        {
            return assets::color{quantize(factor.x), quantize(factor.y), quantize(factor.z), quantize(factor.w)};
        }

        assets::color to_color(const core::math::vec3& factor)
        {
            return assets::color{quantize(factor.x), quantize(factor.y), quantize(factor.z), 255};
        }

        // The cache texture for image @p index of @p document in @p space, or
        // null when it has no decoded pixels (the importer warned). An image
        // with a file of its own is keyed on that file's path — shared with
        // every other loader of it, and followed by a debug hot reload; an
        // embedded image (GLB chunk or data URI) on its document key.
        std::shared_ptr<texture_asset> image_texture(const assets::gltf_document& document,
                                                     asset_cache& cache,
                                                     std::size_t index,
                                                     assets::color_space space)
        {
            if (index >= document.images.size() || !document.images[index].pixels.has_value())
            {
                return nullptr;
            }
            const assets::gltf_image& image = document.images[index];
            if (!image.file.empty())
            {
                return cache.adopt_texture_image(image.file, *image.pixels, space);
            }
            return cache.load_texture_from_image(image.key, *image.pixels, space);
        }

        // The image texture @p texture of @p document samples, or gltf_npos.
        std::size_t texture_image(const assets::gltf_document& document, std::size_t texture)
        {
            return texture < document.textures.size() ? document.textures[texture].image : assets::gltf_npos;
        }

        // The cache textures a material's slots bind, each in the colour
        // space its slot samples it in (null for an empty slot), and the
        // sampling each is read with.
        struct material_maps
        {
            std::shared_ptr<texture_asset> base_color;
            std::shared_ptr<texture_asset> metallic_roughness;
            std::shared_ptr<texture_asset> normal;
            std::shared_ptr<texture_asset> emissive;
            std::shared_ptr<texture_asset> occlusion;
            // KHR_materials_specular's specularTexture (its alpha) and
            // specularColorTexture.
            std::shared_ptr<texture_asset> specular;
            std::shared_ptr<texture_asset> specular_color;
            // KHR_materials_clearcoat's clearcoatTexture (its R),
            // clearcoatRoughnessTexture (its G) and clearcoatNormalTexture.
            std::shared_ptr<texture_asset> clearcoat;
            std::shared_ptr<texture_asset> clearcoat_roughness;
            std::shared_ptr<texture_asset> clearcoat_normal;
            // KHR_materials_sheen's sheenColorTexture (its RGB, sRGB) and
            // sheenRoughnessTexture (its A).
            std::shared_ptr<texture_asset> sheen_color;
            std::shared_ptr<texture_asset> sheen_roughness;
            // KHR_materials_anisotropy's anisotropyTexture (its RG direction
            // and B strength, linear).
            std::shared_ptr<texture_asset> anisotropy;
            // KHR_materials_transmission's transmissionTexture (its R),
            // KHR_materials_volume's thicknessTexture (its G) and
            // KHR_materials_diffuse_transmission's diffuseTransmissionTexture
            // (its A) and diffuseTransmissionColorTexture (its RGB, sRGB).
            std::shared_ptr<texture_asset> transmission;
            std::shared_ptr<texture_asset> thickness;
            std::shared_ptr<texture_asset> diffuse_transmission;
            std::shared_ptr<texture_asset> diffuse_transmission_color;

            gltf_map_samplers samplers;

            // The occlusion texture samples the packed metallic-roughness
            // image with its sampling, so the packed R channel is the
            // occlusion.
            bool occlusion_is_packed{false};
        };

        material_maps
        resolve_maps(const assets::gltf_document& document, asset_cache& cache, const assets::gltf_material& material)
        {
            const auto slot = [&](std::size_t texture, assets::color_space space)
            { return image_texture(document, cache, texture_image(document, texture), space); };

            material_maps maps;
            maps.base_color = slot(material.base_color_texture, material.base_color_space);
            maps.metallic_roughness = slot(material.metallic_roughness_texture, assets::color_space::linear);
            maps.normal = slot(material.normal_texture, assets::color_space::linear);
            maps.emissive = slot(material.emissive_texture, assets::color_space::srgb);
            maps.occlusion = slot(material.occlusion_texture, assets::color_space::linear);
            if (material.specular.has_value())
            {
                maps.specular = slot(material.specular->texture, assets::color_space::linear);
                maps.specular_color = slot(material.specular->color_texture, assets::color_space::srgb);
            }
            if (material.clearcoat.has_value())
            {
                maps.clearcoat = slot(material.clearcoat->texture, assets::color_space::linear);
                maps.clearcoat_roughness = slot(material.clearcoat->roughness_texture, assets::color_space::linear);
                maps.clearcoat_normal = slot(material.clearcoat->normal_texture, assets::color_space::linear);
            }
            if (material.sheen.has_value())
            {
                maps.sheen_color = slot(material.sheen->color_texture, assets::color_space::srgb);
                maps.sheen_roughness = slot(material.sheen->roughness_texture, assets::color_space::linear);
            }
            if (material.anisotropy.has_value())
            {
                maps.anisotropy = slot(material.anisotropy->texture, assets::color_space::linear);
            }
            if (material.transmission.has_value())
            {
                maps.transmission = slot(material.transmission->texture, assets::color_space::linear);
            }
            if (material.volume.has_value())
            {
                maps.thickness = slot(material.volume->thickness_texture, assets::color_space::linear);
            }
            if (material.diffuse_transmission.has_value())
            {
                maps.diffuse_transmission = slot(material.diffuse_transmission->texture, assets::color_space::linear);
                maps.diffuse_transmission_color =
                    slot(material.diffuse_transmission->color_texture, assets::color_space::srgb);
            }
            maps.samplers = gltf_material_samplers(document, material);
            const std::size_t occlusion_image = texture_image(document, material.occlusion_texture);
            maps.occlusion_is_packed =
                occlusion_image != assets::gltf_npos &&
                occlusion_image == texture_image(document, material.metallic_roughness_texture) &&
                maps.samplers.occlusion == maps.samplers.metallic_roughness;
            return maps;
        }

        // The standard_material @p description describes, drawn through the
        // skinning variant when @p skinned.
        std::shared_ptr<standard_material> create_material(renderer& renderer,
                                                           const assets::gltf_material& description,
                                                           const material_maps& maps,
                                                           bool skinned)
        {
            std::shared_ptr<standard_material> material = renderer.create_standard_material();
            material->set_skinned(skinned);
            material->set_base_color(to_color(description.base_color_factor));
            material->set_metalness(std::clamp(description.metallic_factor, 0.0f, 1.0f));
            material->set_roughness(std::clamp(description.roughness_factor, 0.0f, 1.0f));
            material->set_emissive(to_color(description.emissive_factor));
            material->set_emissive_intensity(std::max(description.emissive_strength, 0.0f));
            material->set_params(gltf_material_params(description));
            material->set_alpha_test(description.alpha_mode == assets::gltf_alpha_mode::mask);
            material->set_alpha_cutoff(description.alpha_cutoff);
            // KHR_materials_ior and KHR_materials_specular: the dielectric
            // reflectance's index, tint and weight.
            if (description.ior.has_value())
            {
                material->set_ior(*description.ior);
            }
            if (description.specular.has_value())
            {
                material->set_specular_factor(description.specular->factor);
                material->set_specular_color(description.specular->color_factor);
            }
            // KHR_materials_clearcoat: the layer's amount and roughness.
            if (description.clearcoat.has_value())
            {
                material->set_clearcoat_factor(description.clearcoat->factor);
                material->set_clearcoat_roughness(description.clearcoat->roughness_factor);
            }
            // KHR_materials_sheen: the sheen's colour and roughness.
            if (description.sheen.has_value())
            {
                material->set_sheen_color(description.sheen->color_factor);
                material->set_sheen_roughness(description.sheen->roughness_factor);
            }
            // KHR_materials_anisotropy: the lobe's strength and rotation.
            if (description.anisotropy.has_value())
            {
                material->set_anisotropy_strength(description.anisotropy->strength);
                material->set_anisotropy_rotation(description.anisotropy->rotation);
            }
            // KHR_materials_transmission, KHR_materials_volume (whose
            // thickness and attenuation only a transmissive surface reads)
            // and KHR_materials_diffuse_transmission.
            if (description.transmission.has_value())
            {
                material->set_transmission_factor(description.transmission->factor);
            }
            if (description.volume.has_value())
            {
                material->set_thickness(description.volume->thickness_factor);
                material->set_attenuation_distance(description.volume->attenuation_distance);
                material->set_attenuation_color(description.volume->attenuation_color);
            }
            if (description.diffuse_transmission.has_value())
            {
                material->set_diffuse_transmission_factor(description.diffuse_transmission->factor);
                material->set_diffuse_transmission_color(description.diffuse_transmission->color_factor);
            }

            // Each map binds the cache's texture, shared with the model's
            // textures and followed by a debug hot reload, read with its
            // glTF texture's sampling.
            const gltf_map_samplers& samplers = maps.samplers;
            if (maps.base_color != nullptr)
            {
                material->set_albedo_map(maps.base_color, samplers.base_color);
            }
            if (maps.normal != nullptr)
            {
                material->set_normal_map(maps.normal, samplers.normal);
            }
            if (maps.emissive != nullptr)
            {
                material->set_emissive_map(maps.emissive, samplers.emissive);
            }
            if (maps.specular != nullptr)
            {
                material->set_specular_map(maps.specular, samplers.specular);
            }
            if (maps.specular_color != nullptr)
            {
                material->set_specular_color_map(maps.specular_color, samplers.specular_color);
            }
            if (maps.clearcoat != nullptr)
            {
                material->set_clearcoat_map(maps.clearcoat, samplers.clearcoat);
            }
            if (maps.clearcoat_roughness != nullptr)
            {
                material->set_clearcoat_roughness_map(maps.clearcoat_roughness, samplers.clearcoat_roughness);
            }
            if (maps.clearcoat_normal != nullptr)
            {
                material->set_clearcoat_normal_map(maps.clearcoat_normal, samplers.clearcoat_normal);
            }
            if (maps.sheen_color != nullptr)
            {
                material->set_sheen_color_map(maps.sheen_color, samplers.sheen_color);
            }
            if (maps.sheen_roughness != nullptr)
            {
                material->set_sheen_roughness_map(maps.sheen_roughness, samplers.sheen_roughness);
            }
            if (maps.anisotropy != nullptr)
            {
                material->set_anisotropy_map(maps.anisotropy, samplers.anisotropy);
            }
            if (maps.transmission != nullptr)
            {
                material->set_transmission_map(maps.transmission, samplers.transmission);
            }
            if (maps.thickness != nullptr)
            {
                material->set_thickness_map(maps.thickness, samplers.thickness);
            }
            if (maps.diffuse_transmission != nullptr)
            {
                material->set_diffuse_transmission_map(maps.diffuse_transmission, samplers.diffuse_transmission);
            }
            if (maps.diffuse_transmission_color != nullptr)
            {
                material->set_diffuse_transmission_color_map(maps.diffuse_transmission_color,
                                                             samplers.diffuse_transmission_color);
            }

            // glTF's packed R occlusion / G roughness / B metallic layout is
            // the material's ORM convention, so the texture binds as-is. A
            // separate occlusion texture binds beside it and overrides the
            // packed R; one that is the very same image needs no second
            // binding, the packed R already is the occlusion source.
            const bool has_packed = maps.metallic_roughness != nullptr;
            const bool has_occlusion = maps.occlusion != nullptr;
            if (has_packed)
            {
                material->set_orm_map(maps.metallic_roughness, samplers.metallic_roughness);
            }
            if (has_occlusion && !maps.occlusion_is_packed)
            {
                material->set_occlusion_map(maps.occlusion, samplers.occlusion);
            }
            // Without an occlusion texture the packed map's R channel holds
            // whatever the author left there (often, not always, white), so
            // mute the occlusion term rather than copy the image with R forced
            // to 1. A material with no packed map keeps the default strength.
            if (has_occlusion)
            {
                material->set_occlusion_strength(std::clamp(description.occlusion_strength, 0.0f, 1.0f));
            }
            else if (has_packed)
            {
                material->set_occlusion_strength(0.0f);
            }
            return material;
        }

        bool is_skinned(const std::shared_ptr<mesh_asset>& mesh)
        {
            return mesh != nullptr && mesh->format == assets::vertex_format::position_uv_normal_tangent_skin;
        }
    } // namespace

    gltf_map_samplers gltf_material_samplers(const assets::gltf_document& document,
                                             const assets::gltf_material& description)
    {
        const auto sampler_of = [&document](std::size_t texture)
        { return texture < document.textures.size() ? document.textures[texture].sampler : assets::texture_sampler{}; };

        gltf_map_samplers samplers;
        samplers.base_color = sampler_of(description.base_color_texture);
        samplers.metallic_roughness = sampler_of(description.metallic_roughness_texture);
        samplers.normal = sampler_of(description.normal_texture);
        samplers.occlusion = sampler_of(description.occlusion_texture);
        samplers.emissive = sampler_of(description.emissive_texture);
        // The standard material reads its extension maps through one
        // sampler binding, the first bound one's, so each later one takes
        // that map's sampling.
        struct extension_map
        {
            const char* name;
            std::size_t texture;
            assets::texture_sampler* sampler;
        };
        const assets::gltf_specular specular = description.specular.value_or(assets::gltf_specular{});
        const assets::gltf_clearcoat clearcoat = description.clearcoat.value_or(assets::gltf_clearcoat{});
        const assets::gltf_sheen sheen = description.sheen.value_or(assets::gltf_sheen{});
        const assets::gltf_anisotropy anisotropy = description.anisotropy.value_or(assets::gltf_anisotropy{});
        const assets::gltf_transmission transmission = description.transmission.value_or(assets::gltf_transmission{});
        const assets::gltf_volume volume = description.volume.value_or(assets::gltf_volume{});
        const assets::gltf_diffuse_transmission diffuse =
            description.diffuse_transmission.value_or(assets::gltf_diffuse_transmission{});
        const std::array<extension_map, 12> extension_maps = {{
            {"specularTexture", specular.texture, &samplers.specular},
            {"specularColorTexture", specular.color_texture, &samplers.specular_color},
            {"clearcoatTexture", clearcoat.texture, &samplers.clearcoat},
            {"clearcoatRoughnessTexture", clearcoat.roughness_texture, &samplers.clearcoat_roughness},
            {"clearcoatNormalTexture", clearcoat.normal_texture, &samplers.clearcoat_normal},
            {"sheenColorTexture", sheen.color_texture, &samplers.sheen_color},
            {"sheenRoughnessTexture", sheen.roughness_texture, &samplers.sheen_roughness},
            {"anisotropyTexture", anisotropy.texture, &samplers.anisotropy},
            {"transmissionTexture", transmission.texture, &samplers.transmission},
            {"thicknessTexture", volume.thickness_texture, &samplers.thickness},
            {"diffuseTransmissionTexture", diffuse.texture, &samplers.diffuse_transmission},
            {"diffuseTransmissionColorTexture", diffuse.color_texture, &samplers.diffuse_transmission_color},
        }};
        const extension_map* first = nullptr;
        for (const extension_map& map : extension_maps)
        {
            *map.sampler = sampler_of(map.texture);
            if (texture_image(document, map.texture) == assets::gltf_npos)
            {
                continue;
            }
            if (first == nullptr)
            {
                first = &map;
                continue;
            }
            if (*map.sampler != *first->sampler)
            {
                LOG_WRN("gltf: material '%s' of '%s' gives %s another sampler than %s; it is read with %s's, as the "
                        "material samples its extension maps through one sampler",
                        description.name.c_str(),
                        core::os::generic_path_to_utf8(document.path).c_str(),
                        map.name,
                        first->name,
                        first->name);
                *map.sampler = *first->sampler;
            }
        }
        return samplers;
    }

    material_params gltf_material_params(const assets::gltf_material& description)
    {
        material_params params{};
        params.double_sided = description.double_sided;
        if (description.alpha_mode == assets::gltf_alpha_mode::blend)
        {
            params.transparent = true;
            params.blending = blend_mode::normal;
        }
        return params;
    }

    gltf_model upload_gltf(assets::gltf_document document, asset_cache& cache, renderer& renderer)
    {
        PROFILE_SCOPE("asset upload gltf");
        gltf_model model;

        // Every primitive through the cache. The builder only runs on a
        // miss; a hit shares the upload of an earlier load of this file.
        // Either way the document's copy of the geometry goes.
        model.meshes.resize(document.primitives.size());
        std::size_t uploaded = 0;
        for (std::size_t p = 0; p < document.primitives.size(); ++p)
        {
            assets::gltf_primitive& primitive = document.primitives[p];
            model.meshes[p] = cache.get_or_create_mesh(
                primitive.key, [&primitive]() -> assets::mesh_data { return std::move(primitive.geometry); });
            primitive.geometry = assets::mesh_data{};
            uploaded += model.meshes[p] != nullptr ? 1 : 0;
        }

        // One cache texture per glTF texture, in the colour space the
        // materials sampling it expect.
        model.textures.resize(document.textures.size());
        for (std::size_t t = 0; t < document.textures.size(); ++t)
        {
            const assets::gltf_texture& texture = document.textures[t];
            model.textures[t] = image_texture(document, cache, texture.image, texture.space);
            if (model.textures[t] == nullptr && texture.image < document.images.size() &&
                !document.images[texture.image].file.empty())
            {
                LOG_WRN(
                    "gltf: texture %zu of '%s' could not be loaded", t, core::os::path_to_utf8(document.path).c_str());
            }
        }

        // One material per glTF material, plus the shared default when a
        // primitive names none, and a skinned twin of each of those a
        // skinned primitive draws with. The resolved maps are reused for
        // the twins.
        std::vector<material_maps> maps;
        maps.reserve(document.materials.size());
        model.materials.reserve(document.materials.size());
        for (const assets::gltf_material& material : document.materials)
        {
            maps.push_back(resolve_maps(document, cache, material));
            model.materials.push_back(create_material(renderer, material, maps.back(), false));
        }

        bool needs_default = false;
        bool skinned_default = false;
        std::vector<bool> skinned_use(document.materials.size(), false);
        for (std::size_t p = 0; p < document.primitives.size(); ++p)
        {
            if (model.meshes[p] == nullptr)
            {
                continue;
            }
            const std::size_t material = document.primitives[p].material;
            needs_default = needs_default || material == assets::gltf_npos;
            if (!is_skinned(model.meshes[p]))
            {
                continue;
            }
            if (material == assets::gltf_npos)
            {
                skinned_default = true;
            }
            else if (material < skinned_use.size())
            {
                skinned_use[material] = true;
            }
        }

        // glTF's default material: white, fully metallic, fully rough.
        assets::gltf_material default_description;
        default_description.name = "gltf default";
        if (needs_default)
        {
            model.default_material = create_material(renderer, default_description, material_maps{}, false);
        }
        model.skinned_materials.assign(document.materials.size(), nullptr);
        for (std::size_t m = 0; m < document.materials.size(); ++m)
        {
            if (skinned_use[m])
            {
                model.skinned_materials[m] = create_material(renderer, document.materials[m], maps[m], true);
            }
        }
        if (skinned_default)
        {
            model.skinned_default_material = create_material(renderer, default_description, material_maps{}, true);
        }

        LOG_INF("gltf: loaded '%s' (%zu nodes, %zu primitives, %zu materials, %zu textures)",
                core::os::generic_path_to_utf8(document.path).c_str(),
                document.nodes.size(),
                uploaded,
                model.materials.size(),
                model.textures.size());

        // The pixels live on in the cache's uploads; the model keeps the
        // rest of the document for instantiation.
        for (assets::gltf_image& image : document.images)
        {
            image.pixels.reset();
        }
        model.document = std::move(document);
        return model;
    }
} // namespace rendering_engine
