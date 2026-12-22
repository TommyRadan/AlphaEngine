// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/pipeline_limits.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    std::vector<uint32_t> compile(std::string_view source, gpu::shader_stage stage)
    {
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        return gpu::compile_hlsl_to_spirv(source, stage, gpu::shader_compile_options{});
    }

    // A compute stage writing three storage buffers (group 0, bindings 0 to 2).
    const char* const three_buffers_source = "[[vk::binding(0, 0)]] RWStructuredBuffer<uint> a;\n"
                                             "[[vk::binding(1, 0)]] RWStructuredBuffer<uint> b;\n"
                                             "[[vk::binding(2, 0)]] RWStructuredBuffer<uint> c;\n"
                                             "[numthreads(1, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)\n"
                                             "{\n"
                                             "    a[id.x] = b[id.x] + c[id.x];\n"
                                             "}\n";
} // namespace

TEST_CASE("pipeline limits: a stage's bindings are counted by kind, each binding once")
{
    gpu::shader_reflection reflection;
    reflection.bindings = {
        {0, 0, gpu::reflected_kind::uniform_buffer, "frame"},
        {1, 0, gpu::reflected_kind::texture, "albedo"},
        {1, 1, gpu::reflected_kind::texture, "normal"},
        {1, 2, gpu::reflected_kind::sampler, "albedo_sampler"},
        {1, 3, gpu::reflected_kind::combined_texture_sampler, "legacy"},
        {2, 0, gpu::reflected_kind::storage_buffer, "lights"},
        {2, 1, gpu::reflected_kind::storage_texture, "output"},
        {2, 2, gpu::reflected_kind::acceleration_structure, "scene"},
        // Declared again by another entry point of the module: still one binding.
        {1, 0, gpu::reflected_kind::texture, "albedo"},
    };
    const gpu::stage_binding_counts counts = gpu::count_stage_bindings(gpu::shader_stage::fragment, reflection);
    CHECK(counts.stage == gpu::shader_stage::fragment);
    CHECK(counts.uniform_buffers == 1);
    CHECK(counts.sampled_textures == 3);
    CHECK(counts.samplers == 2);
    CHECK(counts.storage_buffers == 1);
    CHECK(counts.storage_textures == 1);
}

TEST_CASE("pipeline limits: a stage over a limit is named with its kind, count and limit; an unstated limit holds none")
{
    gpu::stage_binding_counts vertex{};
    vertex.stage = gpu::shader_stage::vertex;
    vertex.uniform_buffers = 2;
    gpu::stage_binding_counts fragment{};
    fragment.stage = gpu::shader_stage::fragment;
    fragment.sampled_textures = 17;
    fragment.samplers = 16;
    fragment.storage_buffers = 9;
    const std::vector<gpu::stage_binding_counts> stages{vertex, fragment};

    gpu::device_limits limits{};
    CHECK(gpu::check_pipeline_limits("the lit pass", stages, limits).empty());

    // WebGPU's default limits.
    limits.max_sampled_textures_per_stage = 16;
    limits.max_samplers_per_stage = 16;
    limits.max_storage_buffers_per_stage = 8;
    limits.max_storage_textures_per_stage = 4;
    limits.max_uniform_buffers_per_stage = 12;
    const std::string problems = gpu::check_pipeline_limits("the lit pass", stages, limits);
    CHECK(problems.find("the lit pass: the fragment stage reaches 17 sampled textures, over the device's 16") !=
          std::string::npos);
    CHECK(problems.find("the fragment stage reaches 9 storage buffers, over the device's 8") != std::string::npos);
    // At the limit is within it, and the vertex stage is.
    CHECK(problems.find("samplers") == std::string::npos);
    CHECK(problems.find("vertex") == std::string::npos);
}

TEST_CASE("pipeline limits: the null device refuses a pipeline over its per-stage limits, naming them" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const std::vector<uint32_t> spirv = compile(three_buffers_source, gpu::shader_stage::compute);
    REQUIRE_FALSE(spirv.empty());

    gpu::backend::null::null_device device;
    gpu::bind_group_layout_descriptor layout_descriptor;
    for (uint32_t binding = 0; binding < 3; ++binding)
    {
        gpu::bind_group_layout_entry entry{};
        entry.binding = binding;
        entry.kind = gpu::binding_kind::storage_buffer;
        entry.stages = gpu::shader_stages_compute;
        layout_descriptor.entries.push_back(entry);
    }
    const gpu::bind_group_layout layout = device.create_bind_group_layout(layout_descriptor);
    gpu::shader_module_descriptor module_descriptor{};
    module_descriptor.stage = gpu::shader_stage::compute;
    module_descriptor.code = spirv;
    const gpu::shader_module module = device.create_shader_module(module_descriptor);
    gpu::compute_pipeline_descriptor descriptor{};
    descriptor.compute_shader = module;
    descriptor.bind_group_layouts = {layout};

    // Unstated limits, then room for the three: made.
    CHECK(device.create_compute_pipeline(descriptor).valid());
    gpu::device_limits limits = device.limits();
    limits.max_storage_buffers_per_stage = 3;
    device.set_limits(limits);
    CHECK(device.create_compute_pipeline(descriptor).valid());
    CHECK(device.pipeline_errors().empty());

    // Room for two: refused, the error naming the stage, the kind and the limit.
    limits.max_storage_buffers_per_stage = 2;
    device.set_limits(limits);
    CHECK_FALSE(device.create_compute_pipeline(descriptor).valid());
    REQUIRE(device.pipeline_errors().size() == 1);
    CHECK(device.pipeline_errors().front().find("the compute stage reaches 3 storage buffers, over the device's 2") !=
          std::string::npos);
}
