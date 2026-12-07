// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <assets/texture_sampler.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/sampler_cache.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/passes/scene_pass.hpp>

// What the standard material works out without a device: the dielectric
// reflectance it hands the shader for an index of refraction, the size of
// its record, the samplers its layouts hold and the sampler a map's
// sampling names.

TEST_CASE("standard material: the dielectric reflectance of an index of refraction, exactly 0.04 at 1.5")
{
    using rendering_engine::standard_material;
    // The shader's constant of 0.04, bit for bit, at the default index.
    CHECK(standard_material::dielectric_f0(1.5f) == 0.04f);
    CHECK(standard_material::dielectric_f0(1.0f) == 0.0f);
    CHECK(standard_material::dielectric_f0(1.33f) == doctest::Approx(0.02006).epsilon(0.001));
    CHECK(standard_material::dielectric_f0(2.4f) == doctest::Approx(0.17).epsilon(0.001));
    CHECK(standard_material::dielectric_f0(1.6f) > standard_material::dielectric_f0(1.5f));
}

TEST_CASE("standard material: its record holds twelve parameter rows and the maps' indices")
{
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::standard_material::template_descriptor({});
    CHECK(descriptor.material_record_size == 368);
}

TEST_CASE("standard material: its pipelines hold at most 16 samplers per stage, the extension maps sharing one")
{
    namespace gpu = rendering_engine::gpu;
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::standard_material::template_descriptor({});
    // Direct3D 12's resource binding tier 1 and Vulkan's least
    // maxPerStageDescriptorSamplers allow 16 per stage, counted over the
    // layouts: the scene pass's per-frame group and the material's group
    // (the per-draw group holds no texture).
    const uint32_t frame = gpu::sampler_binding_count(rendering_engine::scene_pass::frame_layout_descriptor());
    const uint32_t material = gpu::sampler_binding_count(descriptor.material_layout);
    CHECK(frame + material <= 16);
    CHECK(gpu::sampler_binding_count(descriptor.draw_layout) == 0);

    // The specular colour map and the clear coat's, the sheen's, the
    // anisotropy's and the transmission's maps read through the specular
    // map's sampler.
    int found = 0;
    for (const gpu::bind_group_layout_entry& entry : descriptor.material_layout.entries)
    {
        if (entry.binding == gpu::shader_bindings::material_specular_color_map ||
            entry.binding == gpu::shader_bindings::material_clearcoat_map ||
            entry.binding == gpu::shader_bindings::material_clearcoat_roughness_map ||
            entry.binding == gpu::shader_bindings::material_clearcoat_normal_map ||
            entry.binding == gpu::shader_bindings::material_sheen_color_map ||
            entry.binding == gpu::shader_bindings::material_sheen_roughness_map ||
            entry.binding == gpu::shader_bindings::material_anisotropy_map ||
            entry.binding == gpu::shader_bindings::material_transmission_map ||
            entry.binding == gpu::shader_bindings::material_thickness_map ||
            entry.binding == gpu::shader_bindings::material_diffuse_transmission_map ||
            entry.binding == gpu::shader_bindings::material_diffuse_transmission_color_map)
        {
            ++found;
            CHECK_FALSE(entry.own_sampler);
        }
        if (entry.binding == gpu::shader_bindings::material_specular_map)
        {
            CHECK(entry.own_sampler);
        }
    }
    CHECK(found == 11);
}

TEST_CASE("standard material: a map's default sampling is its cached texture's own sampler, any other is read as named")
{
    namespace gpu = rendering_engine::gpu;
    using rendering_engine::standard_material;

    // A texture of the asset cache: mipmapped, trilinear, repeating and
    // anisotropic.
    gpu::texture_descriptor cached{};
    cached.mipmaps = true;
    cached.anisotropic = true;
    cached.mipmap_filter = gpu::mipmap_mode::linear;
    CHECK(standard_material::map_sampler_descriptor({}, 8.0f, -0.5f) ==
          gpu::texture_sampler_descriptor(cached, 9, 8.0f, -0.5f));

    // Clamped and mirrored, nearest and without mips: no anisotropy, which
    // would blur the nearest filter, and no bias, with no level to bias.
    assets::texture_sampler pixelated;
    pixelated.wrap_u = assets::texture_wrap::clamp_to_edge;
    pixelated.wrap_v = assets::texture_wrap::mirrored_repeat;
    pixelated.mag_filter = assets::texture_filter::nearest;
    pixelated.min_filter = assets::texture_filter::nearest;
    pixelated.mip_filter = assets::texture_mip_filter::none;
    const gpu::sampler_descriptor exact = standard_material::map_sampler_descriptor(pixelated, 8.0f, -0.5f);
    CHECK(exact.address_u == gpu::address_mode::clamp_edge);
    CHECK(exact.address_v == gpu::address_mode::mirrored_repeat);
    CHECK(exact.address_w == gpu::address_mode::repeat);
    CHECK(exact.mag_filter == gpu::filter_mode::nearest);
    CHECK(exact.min_filter == gpu::filter_mode::nearest);
    CHECK(exact.mipmap == gpu::mipmap_mode::none);
    CHECK(exact.max_anisotropy == 1.0f);
    CHECK(exact.lod_bias == 0.0f);

    // A mip filter keeps the bias; any filter but trilinear drops the
    // anisotropy.
    assets::texture_sampler nearest_levels;
    nearest_levels.mip_filter = assets::texture_mip_filter::nearest;
    const gpu::sampler_descriptor stepped = standard_material::map_sampler_descriptor(nearest_levels, 8.0f, -0.5f);
    CHECK(stepped.mipmap == gpu::mipmap_mode::nearest);
    CHECK(stepped.min_filter == gpu::filter_mode::linear);
    CHECK(stepped.max_anisotropy == 1.0f);
    CHECK(stepped.lod_bias == -0.5f);
}
