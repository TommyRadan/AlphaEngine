// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <rendering_engine/gpu/pipeline_limits.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <rendering_engine/gpu/webgpu_limits.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <tests/support/test_support.hpp>

// The reduced lit path (render_feature::full_lit_path's fallback): what the
// lit fragment stages read of the scene's per-frame group when compiled with
// AE_REDUCED_LIT, held to WebGPU's default limits.

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace bindings = rendering_engine::gpu::shader_bindings;

    struct lit_fragment
    {
        const char* path;
        gpu::shader_defines defines;
    };

    // The maps of the standard material's glTF extensions, each with the extension that samples it.
    gpu::shader_defines extension_maps()
    {
        return {{"USE_SPECULAR_MAP", ""},
                {"USE_SPECULAR_COLOR_MAP", ""},
                {"USE_CLEARCOAT", ""},
                {"USE_CLEARCOAT_MAP", ""},
                {"USE_CLEARCOAT_ROUGHNESS_MAP", ""},
                {"USE_CLEARCOAT_NORMAL_MAP", ""},
                {"USE_SHEEN", ""},
                {"USE_SHEEN_COLOR_MAP", ""},
                {"USE_SHEEN_ROUGHNESS_MAP", ""},
                {"USE_ANISOTROPY", ""},
                {"USE_ANISOTROPY_MAP", ""},
                {"USE_VOLUME", ""},
                {"USE_TRANSMISSION", ""},
                {"USE_TRANSMISSION_MAP", ""},
                {"USE_THICKNESS_MAP", ""},
                {"USE_DIFFUSE_TRANSMISSION", ""},
                {"USE_DIFFUSE_TRANSMISSION_MAP", ""},
                {"USE_DIFFUSE_TRANSMISSION_COLOR_MAP", ""}};
    }

    // Lit fragments with the most textures: the standard material's with each map of its own, the one that also
    // refracts the scene, the one with every map there is, and phong's.
    std::vector<lit_fragment> lit_fragments()
    {
        const gpu::shader_defines maps{{"HAS_TANGENTS", ""},
                                       {"USE_ALBEDO_MAP", ""},
                                       {"USE_NORMAL_MAP", ""},
                                       {"USE_METALLIC_MAP", ""},
                                       {"USE_ROUGHNESS_MAP", ""},
                                       {"USE_OCCLUSION_MAP", ""},
                                       {"USE_EMISSIVE_MAP", ""}};
        gpu::shader_defines transmissive = maps;
        transmissive.push_back({"USE_TRANSMISSION", ""});
        gpu::shader_defines every_map = maps;
        for (const auto& define : extension_maps())
        {
            every_map.push_back(define);
        }
        return {{"materials/standard.hlsl", maps},
                {"materials/standard.hlsl", transmissive},
                {"materials/standard.hlsl", every_map},
                {"materials/phong.hlsl", {}}};
    }

    gpu::shader_reflection reflect(const lit_fragment& fragment, bool reduced)
    {
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        gpu::shader_defines defines = fragment.defines;
        if (reduced)
        {
            defines.push_back({"AE_REDUCED_LIT", ""});
        }
        const std::vector<uint32_t> spirv =
            gpu::compile_library_shader(fragment.path, gpu::shader_stage::fragment, defines, gpu::shader_target::spirv);
        const std::optional<gpu::shader_reflection> reflection = gpu::reflect_spirv(spirv);
        REQUIRE(reflection.has_value());
        return *reflection;
    }

    // The textures and buffers of the scene's per-frame group @p reflection reads. Its samplers are left aside: the
    // copy of the scene is read through the one of the screen-space reflections' history.
    std::set<uint32_t> frame_bindings(const gpu::shader_reflection& reflection)
    {
        std::set<uint32_t> read;
        for (const gpu::reflected_binding& binding : reflection.bindings)
        {
            if (binding.group == 0 && binding.kind != gpu::reflected_kind::sampler)
            {
                read.insert(binding.binding);
            }
        }
        return read;
    }

    // What the reduced lit path leaves out of the scene's per-frame group.
    const std::set<uint32_t> left_out{bindings::decals,
                                      bindings::decal_atlas,
                                      bindings::screen_space_reflection_history,
                                      bindings::ray_traced_shadows,
                                      bindings::light_profiles,
                                      bindings::light_functions,
                                      bindings::ray_traced_reflections,
                                      bindings::ray_traced_reflection_depth,
                                      bindings::screen_probe_irradiance,
                                      bindings::aerial_perspective};
} // namespace

TEST_CASE("reduced lit path: a lit fragment stage keeps to the bindings WebGPU gives by default" *
          doctest::skip(!gpu::has_shader_compiler))
{
    for (const lit_fragment& fragment : lit_fragments())
    {
        CAPTURE(fragment.path);
        CAPTURE(fragment.defines.size());
        const gpu::stage_binding_counts counts =
            gpu::count_stage_bindings(gpu::shader_stage::fragment, reflect(fragment, true));
        CHECK(counts.sampled_textures > 0);
        CHECK(counts.sampled_textures <= gpu::webgpu_default_stage_limits.sampled_textures);
        CHECK(counts.samplers <= gpu::webgpu_default_stage_limits.samplers);
        CHECK(counts.storage_buffers <= gpu::webgpu_default_stage_limits.storage_buffers);
        CHECK(counts.uniform_buffers <= gpu::webgpu_default_stage_limits.uniform_buffers);
    }
}

TEST_CASE("reduced lit path: a lit fragment stage reads no input of the features the path leaves out" *
          doctest::skip(!gpu::has_shader_compiler))
{
    for (const lit_fragment& fragment : lit_fragments())
    {
        CAPTURE(fragment.path);
        const std::set<uint32_t> full = frame_bindings(reflect(fragment, false));
        const std::set<uint32_t> reduced = frame_bindings(reflect(fragment, true));
        // The full path's inputs without those the reduced one leaves out, and nothing besides.
        std::set<uint32_t> expected;
        for (const uint32_t binding : full)
        {
            if (left_out.count(binding) == 0)
            {
                expected.insert(binding);
            }
        }
        CHECK(reduced == expected);
        CHECK(reduced.size() < full.size());
    }
    // The full path of the standard material reads every one of them.
    const std::set<uint32_t> full = frame_bindings(reflect(lit_fragments().front(), false));
    for (const uint32_t binding : left_out)
    {
        CAPTURE(binding);
        CHECK(full.count(binding) == 1);
    }
}

TEST_CASE("reduced lit path: a standard material leaves out its extensions' maps only when they do not fit" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const auto reads_specular_map = [](const lit_fragment& fragment, bool reduced)
    {
        const gpu::shader_reflection reflection = reflect(fragment, reduced);
        return std::any_of(reflection.bindings.begin(),
                           reflection.bindings.end(),
                           [](const gpu::reflected_binding& binding)
                           { return binding.group == 2 && binding.binding == bindings::material_specular_map; });
    };
    lit_fragment fits = lit_fragments().front();
    fits.defines.push_back({"USE_SPECULAR_MAP", ""});
    CHECK(reads_specular_map(fits, true));
    lit_fragment over = fits;
    over.defines.push_back({"USE_SPECULAR_COLOR_MAP", ""});
    CHECK_FALSE(reads_specular_map(over, true));
    CHECK(reads_specular_map(over, false));

    const gpu::stage_binding_counts counts =
        gpu::count_stage_bindings(gpu::shader_stage::fragment, reflect(fits, true));
    CHECK(counts.sampled_textures == gpu::webgpu_default_stage_limits.sampled_textures);
}

TEST_CASE("render feature plan: the hair's simulation runs where its kernels' storage buffers fit a stage" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    uint32_t most = 0;
    for (const char* kernel : {"0", "1", "2"})
    {
        const std::optional<gpu::shader_reflection> reflection =
            gpu::reflect_spirv(gpu::compile_library_shader("passes/hair_simulation.hlsl",
                                                           gpu::shader_stage::compute,
                                                           {{"HAIR_KERNEL", kernel}},
                                                           gpu::shader_target::spirv));
        REQUIRE(reflection.has_value());
        most = std::max(most, gpu::count_stage_bindings(gpu::shader_stage::compute, *reflection).storage_buffers);
    }
    CHECK(most > 0);

    rendering_engine::render_device_caps caps = rendering_engine::render_device_profile(gpu::backend_type::vulkan);
    caps.max_storage_buffers_per_stage = most;
    CHECK(rendering_engine::plan_render_features(caps).runs(rendering_engine::render_feature::hair_simulation));
    caps.max_storage_buffers_per_stage = most - 1;
    CHECK_FALSE(rendering_engine::plan_render_features(caps).runs(rendering_engine::render_feature::hair_simulation));
}
