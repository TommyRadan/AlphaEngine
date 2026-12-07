// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/passes/scene_pass.hpp>

// What the standard material works out without a device: the dielectric
// reflectance it hands the shader for an index of refraction, the size of
// its record, and the samplers its layouts hold.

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

TEST_CASE("standard material: its record holds seven parameter rows and the maps' indices")
{
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::standard_material::template_descriptor({});
    CHECK(descriptor.material_record_size == 240);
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

    // The specular colour map, the clear coat's maps and the sheen's maps
    // read through the specular map's sampler.
    int found = 0;
    for (const gpu::bind_group_layout_entry& entry : descriptor.material_layout.entries)
    {
        if (entry.binding == gpu::shader_bindings::material_specular_color_map ||
            entry.binding == gpu::shader_bindings::material_clearcoat_map ||
            entry.binding == gpu::shader_bindings::material_clearcoat_roughness_map ||
            entry.binding == gpu::shader_bindings::material_clearcoat_normal_map ||
            entry.binding == gpu::shader_bindings::material_sheen_color_map ||
            entry.binding == gpu::shader_bindings::material_sheen_roughness_map)
        {
            ++found;
            CHECK_FALSE(entry.own_sampler);
        }
        if (entry.binding == gpu::shader_bindings::material_specular_map)
        {
            CHECK(entry.own_sampler);
        }
    }
    CHECK(found == 6);
}
