// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <set>
#include <string>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace re = rendering_engine;
namespace gpu = rendering_engine::gpu;

namespace
{
    // The names of the features that take their fallback under @p plan.
    std::set<std::string> fallback_names(const re::render_feature_plan& plan)
    {
        std::set<std::string> names;
        for (const re::render_feature_entry* entry : plan.fallbacks())
        {
            names.insert(entry->name);
        }
        return names;
    }

    re::render_feature_plan plan_for(gpu::backend_type backend)
    {
        return re::plan_render_features(re::render_device_profile(backend));
    }
} // namespace

TEST_CASE("render feature plan: every entry names its feature, what it needs and its fallback")
{
    const re::render_feature_plan plan = re::plan_render_features(re::render_device_caps{});
    std::set<std::string> names;
    for (std::size_t index = 0; index < re::render_feature_count; ++index)
    {
        const re::render_feature_entry& entry = plan.entries()[index];
        CHECK(static_cast<std::size_t>(entry.feature) == index);
        CHECK(std::string(entry.name) == re::render_feature_name(entry.feature));
        CHECK(std::string(entry.needs).size() > 0);
        CHECK(std::string(entry.fallback).size() > 0);
        names.insert(entry.name);
    }
    CHECK(names.size() == re::render_feature_count);
}

TEST_CASE("render feature plan: a Vulkan desktop device runs every full path")
{
    const re::render_feature_plan plan = plan_for(gpu::backend_type::vulkan);
    CHECK(plan.fallbacks().empty());
    CHECK(plan.runs(re::render_feature::mesh_shader_clusters));
    CHECK(plan.runs(re::render_feature::bindless_materials));
    CHECK(plan.runs(re::render_feature::ray_traced_shadows));
    CHECK(plan.runs(re::render_feature::async_compute));
}

TEST_CASE("render feature plan: Direct3D 12 falls back on the bindless tier, async compute and sized points alone")
{
    const re::render_feature_plan plan = plan_for(gpu::backend_type::d3d12);
    CHECK(fallback_names(plan) ==
          std::set<std::string>{"bindless_materials", "async_compute", "path_tracer_maps", "sized_points"});
    CHECK(std::string(plan.entry(re::render_feature::bindless_materials).fallback) ==
          "each material instance binds a group of its own");
    CHECK(plan.entry(re::render_feature::async_compute).missing == "an async compute queue");
}

TEST_CASE(
    "render feature plan: Metal runs temporal AA in place of FSR 2, issues every indirect record and times no pass")
{
    const re::render_feature_plan plan = plan_for(gpu::backend_type::metal);
    CHECK(fallback_names(plan) ==
          std::set<std::string>{
              "indirect_draw_count", "bindless_materials", "async_compute", "fsr2", "gpu_timing", "path_tracer_maps"});
    CHECK(std::string(plan.entry(re::render_feature::fsr2).fallback) == "temporal AA in its place");
    CHECK(plan.entry(re::render_feature::fsr2).missing.find("r32_uint") != std::string::npos);
    CHECK(plan.runs(re::render_feature::variable_rate_shading));
    CHECK(plan.runs(re::render_feature::mesh_shader_clusters));
}

TEST_CASE("render feature plan: WebGPU draws clusters through vertex pipelines and the sun through shadow maps")
{
    const re::render_feature_plan plan = plan_for(gpu::backend_type::webgpu);
    CHECK(fallback_names(plan) == std::set<std::string>{"indirect_draw_count",
                                                        "mesh_shader_clusters",
                                                        "bindless_materials",
                                                        "async_compute",
                                                        "fsr2",
                                                        "ray_traced_shadows",
                                                        "ray_traced_reflections",
                                                        "dynamic_irradiance",
                                                        "screen_probes",
                                                        "path_tracer_hardware",
                                                        "path_tracer_maps",
                                                        "variable_rate_shading",
                                                        "gpu_prefilter",
                                                        "sized_points",
                                                        "gpu_timing"});
    CHECK(std::string(plan.entry(re::render_feature::mesh_shader_clusters).fallback) ==
          "the clusters drawn through vertex pipelines");
    CHECK(plan.entry(re::render_feature::mesh_shader_clusters).missing == "mesh shaders");
    CHECK(std::string(plan.entry(re::render_feature::ray_traced_shadows).fallback) == "the shadow maps");
    CHECK(plan.entry(re::render_feature::ray_traced_shadows).missing == "ray queries");
    // Compute and indirect draws are WebGPU's core: the GPU culling, the particles and the screen-space effects run.
    CHECK(plan.runs(re::render_feature::gpu_culling));
    CHECK(plan.runs(re::render_feature::particles));
    CHECK(plan.runs(re::render_feature::screen_space_effects));
    // WebGPU's default limit, a browser device's, holds the shadow maps to 8192 texels a side.
    CHECK(plan.clamp_texture_size(16384) == 8192);
    CHECK(plan.clamp_texture_size(4096) == 4096);
}

TEST_CASE("render feature plan: a WebGPU device at the default limits takes the reduced lit path")
{
    const re::render_feature_plan desktop = plan_for(gpu::backend_type::webgpu);
    CHECK(desktop.runs(re::render_feature::full_lit_path));
    const re::render_feature_plan plan = re::plan_render_features(re::render_device_profile_webgpu_defaults());

    // Everything the desktop tier falls back from, what the reduced lit path leaves out, and the hair, whose
    // kernels reach more storage buffers than a stage has by default.
    std::set<std::string> expected = fallback_names(desktop);
    const std::set<std::string> left_out{"full_lit_path",
                                         "surface_cache",
                                         "screen_space_reflections",
                                         "distance_field_shadows",
                                         "decals",
                                         "light_functions",
                                         "light_profiles",
                                         "material_extension_maps",
                                         "surface_aerial_perspective",
                                         "hair_simulation"};
    for (const std::string& name : left_out)
    {
        CHECK(expected.insert(name).second);
    }
    CHECK(fallback_names(plan) == expected);

    const re::render_feature_entry& lit = plan.entry(re::render_feature::full_lit_path);
    CHECK(std::string(lit.fallback) == "the reduced lit path");
    CHECK(lit.missing == "48 sampled textures per shader stage (the device has 16), "
                         "10 storage buffers per shader stage (the device has 8)");
    for (const re::render_feature feature : {re::render_feature::ray_traced_shadows,
                                             re::render_feature::ray_traced_reflections,
                                             re::render_feature::screen_probes})
    {
        CHECK(plan.entry(feature).missing == "ray queries, the full lit path");
    }
    for (const re::render_feature feature : {re::render_feature::surface_cache,
                                             re::render_feature::screen_space_reflections,
                                             re::render_feature::distance_field_shadows,
                                             re::render_feature::decals,
                                             re::render_feature::light_functions,
                                             re::render_feature::light_profiles,
                                             re::render_feature::material_extension_maps,
                                             re::render_feature::surface_aerial_perspective})
    {
        CHECK(plan.entry(feature).missing == "the full lit path");
    }
    CHECK(std::string(plan.entry(re::render_feature::ray_traced_reflections).fallback) ==
          "the reflection probes and the environment");
    CHECK(std::string(plan.entry(re::render_feature::screen_probes).fallback) ==
          "no screen probes; the lighting stays baked");
    CHECK(std::string(plan.entry(re::render_feature::decals).fallback) == "no decal is drawn");
    CHECK(std::string(plan.entry(re::render_feature::surface_aerial_perspective).fallback) ==
          "the lit surfaces estimate the air in front of them, lit all the way as it is at the camera");
    CHECK(plan.entry(re::render_feature::hair_simulation).missing ==
          "9 storage buffers per shader stage (the device has 8)");
    // The shadow maps, the ambient occlusion, the probes, the particles and the air's volume, which the particles, the
    // hair and the clouds read, stay.
    CHECK(plan.runs(re::render_feature::aerial_perspective));
    CHECK(plan.runs(re::render_feature::screen_space_effects));
    CHECK(plan.runs(re::render_feature::reflection_probes));
    CHECK(plan.runs(re::render_feature::particles));
    CHECK(plan.runs(re::render_feature::scene_color_copy));
}

TEST_CASE("render feature plan: a device short of one of the desktop tier's limits takes the reduced lit path")
{
    re::render_device_caps caps = re::render_device_profile(gpu::backend_type::vulkan);
    REQUIRE(re::plan_render_features(caps).runs(re::render_feature::full_lit_path));
    caps.max_sampled_textures_per_stage = 48;
    caps.max_storage_buffers_per_stage = 10;
    CHECK(re::plan_render_features(caps).fallbacks().empty());

    caps.max_storage_buffers_per_stage = 9;
    const re::render_feature_plan plan = re::plan_render_features(caps);
    CHECK(plan.entry(re::render_feature::full_lit_path).missing ==
          "10 storage buffers per shader stage (the device has 9)");
    // Its ray queries no longer reach the lit surfaces; the path tracer's stay.
    CHECK(plan.entry(re::render_feature::ray_traced_shadows).missing == "the full lit path");
    CHECK(plan.runs(re::render_feature::path_tracer_hardware));
}

TEST_CASE("render feature plan: a game runs on the reduced lit path only when it says it supports it")
{
    const re::render_feature_plan desktop = plan_for(gpu::backend_type::webgpu);
    CHECK(re::unsupported_device_problem(desktop, false).empty());
    CHECK(re::unsupported_device_problem(desktop, true).empty());

    const re::render_feature_plan plan = re::plan_render_features(re::render_device_profile_webgpu_defaults());
    CHECK(re::unsupported_device_problem(plan, true).empty());
    const std::string problem = re::unsupported_device_problem(plan, false);
    CHECK(problem.find("does not support this device") != std::string::npos);
    CHECK(problem.find("48 sampled textures per shader stage (the device has 16)") != std::string::npos);
    CHECK(problem.find("graphics.reduced_lit_path") != std::string::npos);
}

TEST_CASE("render feature plan: a device without compute takes every compute path's fallback")
{
    const re::render_feature_plan plan = plan_for(gpu::backend_type::null);
    // The lit surfaces' inputs are no compute path, and a device that states no limit takes them all.
    const std::set<std::string> full{"full_lit_path",
                                     "decals",
                                     "light_functions",
                                     "light_profiles",
                                     "material_extension_maps",
                                     "surface_aerial_perspective",
                                     "shadow_map_size"};
    for (const re::render_feature_entry& entry : plan.entries())
    {
        CAPTURE(entry.name);
        CHECK(entry.full == (full.count(entry.name) == 1));
    }
    CHECK(plan.entry(re::render_feature::gpu_culling).missing == "compute, indirect draws");
    CHECK(plan.entry(re::render_feature::ray_traced_reflections).missing == "ray queries, compute");
    CHECK(plan.entry(re::render_feature::fsr2).missing == "compute");
    // No limit known: the size asked for stands.
    CHECK(plan.clamp_texture_size(32768) == 32768);
}

TEST_CASE("render feature plan: FSR 2 names the formats the device lacks")
{
    re::render_device_caps caps = re::render_device_profile(gpu::backend_type::vulkan);
    caps.fsr2_format_problem = "texture uses FSR 2 needs: r16_float (storage)";
    const re::render_feature_plan plan = re::plan_render_features(caps);
    CHECK_FALSE(plan.runs(re::render_feature::fsr2));
    CHECK(plan.entry(re::render_feature::fsr2).missing == caps.fsr2_format_problem);
}

TEST_CASE("render feature plan: mesh shaders without indirect draws draw clusters through vertex pipelines")
{
    re::render_device_caps caps = re::render_device_profile(gpu::backend_type::vulkan);
    caps.indirect_draw = false;
    const re::render_feature_plan plan = re::plan_render_features(caps);
    CHECK_FALSE(plan.runs(re::render_feature::mesh_shader_clusters));
    CHECK_FALSE(plan.runs(re::render_feature::gpu_culling));
    CHECK(plan.entry(re::render_feature::mesh_shader_clusters).missing == "indirect draws");
}

TEST_CASE("render feature plan: the null device's caps plan as its features read")
{
    gpu::backend::null::null_device device;
    const re::render_device_caps caps = re::render_device_caps_of(device);
    CHECK(caps.compute == device.features().compute);
    CHECK(caps.ray_query == device.features().ray_query);
    CHECK(caps.max_texture_size_2d == device.limits().max_texture_size_2d);
    CHECK(caps.max_sampled_textures_per_stage == device.limits().max_sampled_textures_per_stage);
    CHECK(caps.max_storage_buffers_per_stage == device.limits().max_storage_buffers_per_stage);
    const re::render_feature_plan plan = re::plan_render_features(device);
    CHECK(plan.runs(re::render_feature::gpu_culling) == (caps.compute && caps.indirect_draw));
}

TEST_CASE("render feature plan: the compute paths run on every backend with compute and name their fallback without it")
{
    const re::render_feature render_features[] = {re::render_feature::scene_color_copy,
                                                  re::render_feature::path_tracer,
                                                  re::render_feature::fluids,
                                                  re::render_feature::hair_simulation,
                                                  re::render_feature::lightmap_baking,
                                                  re::render_feature::surface_cache,
                                                  re::render_feature::distance_fields};
    for (const gpu::backend_type backend :
         {gpu::backend_type::vulkan, gpu::backend_type::d3d12, gpu::backend_type::metal, gpu::backend_type::webgpu})
    {
        const re::render_feature_plan plan = plan_for(backend);
        for (const re::render_feature feature : render_features)
        {
            CHECK(plan.runs(feature));
        }
    }
    const re::render_feature_plan none = plan_for(gpu::backend_type::null);
    CHECK(std::string(none.entry(re::render_feature::scene_color_copy).fallback) ==
          "the transmissive surfaces refract a black stand-in for the scene behind them");
    CHECK(std::string(none.entry(re::render_feature::path_tracer).fallback) ==
          "no path tracing; the view is rasterised");
    CHECK(std::string(none.entry(re::render_feature::fluids).fallback) == "no fluid is simulated");
    CHECK(std::string(none.entry(re::render_feature::hair_simulation).fallback) ==
          "the hair draws as cards in its rest shape, placed by its roots");
    CHECK(std::string(none.entry(re::render_feature::lightmap_baking).fallback) ==
          "no lightmap or irradiance volume is baked");
    for (const re::render_feature feature : render_features)
    {
        CHECK(none.entry(feature).missing == "compute");
    }
}

TEST_CASE("render feature plan: the aerial perspective needs compute and a half-float storage texture")
{
    for (const gpu::backend_type backend :
         {gpu::backend_type::vulkan, gpu::backend_type::d3d12, gpu::backend_type::metal, gpu::backend_type::webgpu})
    {
        CHECK(plan_for(backend).runs(re::render_feature::aerial_perspective));
    }
    re::render_device_caps caps = re::render_device_profile(gpu::backend_type::vulkan);
    caps.rgba16_float_storage = false;
    const re::render_feature_plan plan = re::plan_render_features(caps);
    CHECK_FALSE(plan.runs(re::render_feature::aerial_perspective));
    CHECK(plan.entry(re::render_feature::aerial_perspective).missing == "rgba16_float storage");
    CHECK(std::string(plan.entry(re::render_feature::aerial_perspective).fallback) ==
          "no air in front of the surfaces; the atmosphere shows in the sky and the light alone");
    CHECK(plan_for(gpu::backend_type::null).entry(re::render_feature::aerial_perspective).missing ==
          "compute, rgba16_float storage");
}

TEST_CASE("render feature plan: the path tracer walks its own hierarchy where the device has no ray queries")
{
    CHECK(plan_for(gpu::backend_type::vulkan).runs(re::render_feature::path_tracer_hardware));
    CHECK(plan_for(gpu::backend_type::metal).runs(re::render_feature::path_tracer_hardware));
    const re::render_feature_plan web = plan_for(gpu::backend_type::webgpu);
    CHECK(web.runs(re::render_feature::path_tracer));
    CHECK_FALSE(web.runs(re::render_feature::path_tracer_hardware));
    CHECK(std::string(web.entry(re::render_feature::path_tracer_hardware).fallback) ==
          "the path tracer walks its own hierarchy in compute");
    // Its hits read their maps through the bindless tables where the device has them.
    CHECK(plan_for(gpu::backend_type::vulkan).runs(re::render_feature::path_tracer_maps));
    CHECK_FALSE(web.runs(re::render_feature::path_tracer_maps));
    CHECK(web.entry(re::render_feature::path_tracer_maps).missing == "the bindless tier");
}

TEST_CASE("render feature plan: the screen probes trace the global distance field where the device has no ray queries")
{
    const re::render_feature_plan web = plan_for(gpu::backend_type::webgpu);
    CHECK(web.runs(re::render_feature::surface_cache));
    CHECK(web.runs(re::render_feature::distance_fields));
    CHECK_FALSE(web.runs(re::render_feature::screen_probes));
    CHECK(std::string(web.entry(re::render_feature::screen_probes).fallback) ==
          "the screen probes trace the global distance field");
}

TEST_CASE("render feature plan: WebGPU convolves the image-based lighting on the CPU and times no pass")
{
    const re::render_feature_plan web = plan_for(gpu::backend_type::webgpu);
    CHECK(std::string(web.entry(re::render_feature::gpu_prefilter).fallback) ==
          "the image-based lighting and the shading tables are convolved on the CPU");
    CHECK(web.entry(re::render_feature::gpu_prefilter).missing == "compute writing cube mip levels");
    CHECK(std::string(web.entry(re::render_feature::gpu_timing).fallback) == "no per-pass GPU times");
    CHECK(plan_for(gpu::backend_type::d3d12).runs(re::render_feature::gpu_prefilter));
    CHECK(plan_for(gpu::backend_type::d3d12).runs(re::render_feature::gpu_timing));
}

TEST_CASE("render feature plan: a point draws one pixel where the vertex stage cannot size it")
{
    CHECK(plan_for(gpu::backend_type::vulkan).runs(re::render_feature::sized_points));
    CHECK(plan_for(gpu::backend_type::metal).runs(re::render_feature::sized_points));
    for (const gpu::backend_type backend : {gpu::backend_type::d3d12, gpu::backend_type::webgpu})
    {
        const re::render_feature_plan plan = plan_for(backend);
        CHECK_FALSE(plan.runs(re::render_feature::sized_points));
        CHECK(std::string(plan.entry(re::render_feature::sized_points).fallback) == "each point draws one pixel");
        CHECK(plan.entry(re::render_feature::sized_points).missing == "point sizes");
    }
}

TEST_CASE("render feature plan: variable-rate shading needs compute beside a rate image or a rate map")
{
    CHECK(plan_for(gpu::backend_type::vulkan).runs(re::render_feature::variable_rate_shading));
    CHECK(plan_for(gpu::backend_type::metal).runs(re::render_feature::variable_rate_shading));
    re::render_device_caps caps = re::render_device_profile(gpu::backend_type::vulkan);
    caps.compute = false;
    const re::render_feature_plan plan = re::plan_render_features(caps);
    CHECK_FALSE(plan.runs(re::render_feature::variable_rate_shading));
    CHECK(plan.entry(re::render_feature::variable_rate_shading).missing == "compute");
    CHECK(std::string(plan.entry(re::render_feature::variable_rate_shading).fallback) ==
          "everything shades at full rate");
}

TEST_CASE("render feature plan: the dynamic irradiance volumes need rgba16_float storage for their pages")
{
    re::render_device_caps caps = re::render_device_profile(gpu::backend_type::vulkan);
    CHECK(re::plan_render_features(caps).runs(re::render_feature::dynamic_irradiance));
    caps.rgba16_float_storage = false;
    const re::render_feature_plan plan = re::plan_render_features(caps);
    CHECK_FALSE(plan.runs(re::render_feature::dynamic_irradiance));
    CHECK(plan.entry(re::render_feature::dynamic_irradiance).missing == "rgba16_float storage");
    CHECK(std::string(plan.entry(re::render_feature::dynamic_irradiance).fallback) ==
          "the irradiance volumes' baked probes");
    // The other ray-traced paths write no such page.
    CHECK(plan.runs(re::render_feature::ray_traced_shadows));
}

TEST_CASE("render feature plan: the Metal and WebGPU profiles name every format use FSR 2 misses there")
{
    CHECK(plan_for(gpu::backend_type::metal).entry(re::render_feature::fsr2).missing ==
          "texture uses FSR 2 needs: r32_uint (storage atomics), rg32_float (storage reads)");
    CHECK(plan_for(gpu::backend_type::webgpu).entry(re::render_feature::fsr2).missing ==
          "texture uses FSR 2 needs: r32_uint (storage atomics), rg16_float (storage), "
          "r16_float (storage), r8_unorm (storage), rg8_unorm (storage), rg32_float (storage reads)");
}
