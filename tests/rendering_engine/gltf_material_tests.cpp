// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <string_view>

#include <assets/gltf_importer.hpp>
#include <assets/texture_sampler.hpp>
#include <core/log.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <tests/support/test_support.hpp>

using rendering_engine::gltf_material_params;
using rendering_engine::make_pipeline_variant_key;
using rendering_engine::material_params;

namespace
{
    // Whether the log ring holds a glTF warning holding @p text.
    bool warned(std::string_view text)
    {
        for (const core::logging::record& message : core::logging::recent_messages())
        {
            if (message.level >= core::logging::verbosity::warn && message.text.find("gltf:") != std::string::npos &&
                message.text.find(text) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }

    // A texture of the document's one image, read with @p sampler.
    assets::gltf_texture texture_with(const assets::texture_sampler& sampler)
    {
        assets::gltf_texture texture;
        texture.image = 0;
        texture.sampler = sampler;
        return texture;
    }
} // namespace

TEST_CASE("gltf material: an opaque single-sided material keeps the default parameters")
{
    const material_params params = gltf_material_params(assets::gltf_material{});
    CHECK_FALSE(params.transparent);
    CHECK_FALSE(params.double_sided);
    CHECK(make_pipeline_variant_key(params, 0).cull == rendering_engine::gpu::cull_mode::back);
}

TEST_CASE("gltf material: a double-sided material is not back-face culled")
{
    assets::gltf_material description{};
    description.double_sided = true;
    const material_params params = gltf_material_params(description);
    CHECK(params.double_sided);
    CHECK(make_pipeline_variant_key(params, 0).cull == rendering_engine::gpu::cull_mode::none);
}

TEST_CASE("gltf material: BLEND draws in the transparent queue with straight alpha")
{
    assets::gltf_material description{};
    description.alpha_mode = assets::gltf_alpha_mode::blend;
    const material_params params = gltf_material_params(description);
    CHECK(params.transparent);
    CHECK(params.blending == rendering_engine::blend_mode::normal);
    const auto key = make_pipeline_variant_key(params, 0);
    CHECK(key.blending == rendering_engine::blend_mode::normal);
    CHECK_FALSE(key.depth_write);
}

TEST_CASE("gltf material: MASK stays opaque (the cut-out is the standard material's alpha test)")
{
    assets::gltf_material description{};
    description.alpha_mode = assets::gltf_alpha_mode::mask;
    const material_params params = gltf_material_params(description);
    CHECK_FALSE(params.transparent);
    CHECK(make_pipeline_variant_key(params, 0).depth_write);
}

TEST_CASE("gltf material: each map is read with its texture's sampler, the default for an empty slot")
{
    assets::texture_sampler clamped;
    clamped.wrap_u = assets::texture_wrap::clamp_to_edge;
    assets::texture_sampler pixelated;
    pixelated.mag_filter = assets::texture_filter::nearest;
    pixelated.min_filter = assets::texture_filter::nearest;
    assets::texture_sampler mirrored;
    mirrored.wrap_v = assets::texture_wrap::mirrored_repeat;

    assets::gltf_document document;
    document.images.resize(1);
    document.textures = {texture_with(clamped), texture_with(pixelated), texture_with(mirrored), texture_with({})};
    assets::gltf_material description;
    description.base_color_texture = 0;
    description.normal_texture = 1;
    description.metallic_roughness_texture = 2;
    description.occlusion_texture = 3;
    description.emissive_texture = 9; // past the document's textures

    const rendering_engine::gltf_map_samplers samplers =
        rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.base_color == clamped);
    CHECK(samplers.normal == pixelated);
    CHECK(samplers.metallic_roughness == mirrored);
    CHECK(samplers.occlusion == assets::texture_sampler{});
    CHECK(samplers.emissive == assets::texture_sampler{});
    CHECK(samplers.specular == assets::texture_sampler{});
    CHECK(samplers.specular_color == assets::texture_sampler{});
    CHECK(samplers.clearcoat == assets::texture_sampler{});
    CHECK(samplers.clearcoat_roughness == assets::texture_sampler{});
    CHECK(samplers.clearcoat_normal == assets::texture_sampler{});
    CHECK(samplers.sheen_color == assets::texture_sampler{});
    CHECK(samplers.sheen_roughness == assets::texture_sampler{});
    CHECK(samplers.anisotropy == assets::texture_sampler{});
    CHECK(samplers.transmission == assets::texture_sampler{});
    CHECK(samplers.thickness == assets::texture_sampler{});
    CHECK(samplers.diffuse_transmission == assets::texture_sampler{});
    CHECK(samplers.diffuse_transmission_color == assets::texture_sampler{});
}

TEST_CASE("gltf material: the extension maps take the first one's sampler, warned about when their own differs")
{
    assets::texture_sampler clamped;
    clamped.wrap_u = assets::texture_wrap::clamp_to_edge;
    clamped.wrap_v = assets::texture_wrap::clamp_to_edge;
    assets::texture_sampler pixelated;
    pixelated.mag_filter = assets::texture_filter::nearest;

    assets::gltf_document document;
    document.images.resize(1);
    assets::gltf_texture imageless = texture_with(pixelated);
    imageless.image = assets::gltf_npos;
    document.textures = {texture_with(clamped), texture_with(pixelated), texture_with(clamped), imageless};
    assets::gltf_material description;
    description.name = "shiny";
    description.specular = assets::gltf_specular{.texture = 0, .color_texture = 1};

    const tests::scoped_log_level loud{core::logging::verbosity::warn};
    const std::string_view warning = "material 'shiny' of '' gives specularColorTexture another sampler";
    core::logging::clear_recent_messages();
    rendering_engine::gltf_map_samplers samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.specular == clamped);
    CHECK(samplers.specular_color == clamped);
    CHECK(warned(warning));

    // The same sampler on both is no conflict.
    description.specular->color_texture = 2;
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.specular_color == clamped);
    CHECK_FALSE(warned("gives specularColorTexture"));

    // Without a specular map to share with (none named, or one with no
    // image), the specular colour map keeps its own.
    for (const std::size_t specular : {assets::gltf_npos, std::size_t{3}})
    {
        CAPTURE(specular);
        description.specular->texture = specular;
        description.specular->color_texture = 1;
        core::logging::clear_recent_messages();
        samplers = rendering_engine::gltf_material_samplers(document, description);
        CHECK(samplers.specular_color == pixelated);
        CHECK_FALSE(warned("gives specularColorTexture"));
    }

    // The clear coat maps follow the specular maps: with the specular map
    // first, they take its sampler.
    description.specular = assets::gltf_specular{.texture = 0};
    description.clearcoat = assets::gltf_clearcoat{.roughness_texture = 1};
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.specular == clamped);
    CHECK(samplers.clearcoat_roughness == clamped);
    CHECK(warned("gives clearcoatRoughnessTexture another sampler than specularTexture"));

    // With no specular map, the first clear coat map with an image comes
    // first, and the later ones take its sampler.
    description.specular.reset();
    description.clearcoat = assets::gltf_clearcoat{.texture = 3, .roughness_texture = 1, .normal_texture = 0};
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.clearcoat == pixelated);
    CHECK(samplers.clearcoat_roughness == pixelated);
    CHECK(samplers.clearcoat_normal == pixelated);
    CHECK(warned("gives clearcoatNormalTexture another sampler than clearcoatRoughnessTexture"));
    CHECK_FALSE(warned("gives clearcoatRoughnessTexture"));

    // The sheen's maps come after the clear coat's: they take the first
    // clear coat map's sampler, and alone the sheen colour map comes first.
    description.clearcoat = assets::gltf_clearcoat{.texture = 0};
    description.sheen = assets::gltf_sheen{.color_texture = 1, .roughness_texture = 2};
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.sheen_color == clamped);
    CHECK(samplers.sheen_roughness == clamped);
    CHECK(warned("gives sheenColorTexture another sampler than clearcoatTexture"));
    CHECK_FALSE(warned("gives sheenRoughnessTexture"));

    description.clearcoat.reset();
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.sheen_color == pixelated);
    CHECK(samplers.sheen_roughness == pixelated);
    CHECK(warned("gives sheenRoughnessTexture another sampler than sheenColorTexture"));

    // The anisotropy's map comes last: it takes the first one's sampler,
    // and alone keeps its own.
    description.anisotropy = assets::gltf_anisotropy{.strength = 1.0f, .texture = 0};
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.anisotropy == pixelated);
    CHECK(warned("gives anisotropyTexture another sampler than sheenColorTexture"));

    description.sheen.reset();
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.anisotropy == clamped);
    CHECK_FALSE(warned("gives anisotropyTexture"));

    // The transmission's, the volume's and the diffuse transmission's maps
    // come after the sheen's, in that order.
    description.anisotropy.reset();
    description.transmission = assets::gltf_transmission{.texture = 0};
    description.volume = assets::gltf_volume{.thickness_texture = 1};
    description.diffuse_transmission = assets::gltf_diffuse_transmission{.texture = 2, .color_texture = 1};
    core::logging::clear_recent_messages();
    samplers = rendering_engine::gltf_material_samplers(document, description);
    CHECK(samplers.transmission == clamped);
    CHECK(samplers.thickness == clamped);
    CHECK(samplers.diffuse_transmission == clamped);
    CHECK(samplers.diffuse_transmission_color == clamped);
    CHECK(warned("gives thicknessTexture another sampler than transmissionTexture"));
    CHECK(warned("gives diffuseTransmissionColorTexture another sampler than transmissionTexture"));
    CHECK_FALSE(warned("gives diffuseTransmissionTexture"));
}
