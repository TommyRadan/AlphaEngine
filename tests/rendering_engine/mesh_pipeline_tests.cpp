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
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // A task stage that launches one mesh workgroup, and a mesh stage that
    // writes one triangle from a storage buffer (group 0, binding 1) and a
    // pushed index.
    constexpr std::string_view mesh_source = R"(
struct task_payload { uint first; };
groupshared task_payload s_payload;

[numthreads(32, 1, 1)]
void as_main(uint lane : SV_GroupThreadID)
{
    s_payload.first = lane;
    DispatchMesh(1, 1, 1, s_payload);
}

struct varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 colour : COLOR;
};
struct push { uint index; };
[[vk::push_constant]] ConstantBuffer<push> u_push;
[[vk::binding(1, 0)]] StructuredBuffer<float4> positions;

[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void ms_main(uint lane : SV_GroupThreadID, in payload task_payload p, out vertices varyings verts[64], out indices uint3 triangles[124])
{
    SetMeshOutputCounts(3, 1);
    if (lane < 3)
    {
        varyings v;
        v.position = positions[u_push.index + lane + p.first];
        v.colour = float3(1.0, 0.0, 0.0);
        verts[lane] = v;
    }
    if (lane == 0)
    {
        triangles[0] = uint3(0, 1, 2);
    }
}

float4 ps_main(float3 colour : COLOR) : SV_Target0
{
    return float4(colour, 1.0);
}
)";

    std::vector<uint32_t> compile(gpu::shader_stage stage)
    {
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        return gpu::compile_hlsl_to_spirv(mesh_source, stage, gpu::shader_compile_options{});
    }

    gpu::shader_module create_module(rendering_engine::gpu::backend::null::null_device& device, gpu::shader_stage stage)
    {
        gpu::shader_module_descriptor descriptor{};
        descriptor.stage = stage;
        descriptor.code = compile(stage);
        return device.create_shader_module(descriptor);
    }

    gpu::bind_group_layout_descriptor positions_layout(gpu::shader_stages stages)
    {
        gpu::bind_group_layout_entry entry{1, gpu::binding_kind::storage_buffer};
        entry.stages = stages;
        gpu::bind_group_layout_descriptor descriptor;
        descriptor.entries.push_back(entry);
        return descriptor;
    }
} // namespace

TEST_CASE("mesh pipeline: the descriptor rules hold a mesh pipeline to a mesh stage and nothing of a vertex one")
{
    gpu::pipeline_descriptor vertex{};
    vertex.vertex_shader = gpu::shader_module{1};
    CHECK_FALSE(gpu::is_mesh_pipeline(vertex));
    CHECK(gpu::mesh_pipeline_problems(vertex).empty());

    gpu::pipeline_descriptor mesh{};
    mesh.task_shader = gpu::shader_module{2};
    mesh.mesh_shader = gpu::shader_module{3};
    mesh.fragment_shader = gpu::shader_module{4};
    CHECK(gpu::is_mesh_pipeline(mesh));
    CHECK(gpu::mesh_pipeline_problems(mesh).empty());
    const auto stages = gpu::graphics_stages(mesh);
    CHECK(stages[5] == mesh.task_shader);
    CHECK(stages[6] == mesh.mesh_shader);

    gpu::pipeline_descriptor task_alone{};
    task_alone.task_shader = gpu::shader_module{2};
    CHECK(gpu::mesh_pipeline_problems(task_alone).find("task stage") != std::string::npos);

    gpu::pipeline_descriptor mixed = mesh;
    mixed.vertex_shader = gpu::shader_module{1};
    mixed.vertex_buffers.emplace_back();
    mixed.topology = gpu::primitive_topology::lines;
    const std::string problems = gpu::mesh_pipeline_problems(mixed);
    CHECK(problems.find("no vertex stage") != std::string::npos);
    CHECK(problems.find("no vertex buffers") != std::string::npos);
    CHECK(problems.find("draws triangles") != std::string::npos);
}

TEST_CASE("mesh pipeline: task and mesh stages compile and are checked against the stages their layouts name" *
          doctest::skip(!gpu::has_shader_compiler))
{
    for (const gpu::shader_stage stage : {gpu::shader_stage::task, gpu::shader_stage::mesh})
    {
        CHECK(gpu::shader_stage_from_name(gpu::shader_stage_name(stage)) == stage);
    }
    CHECK(gpu::default_entry_point(gpu::shader_stage::task) == "as_main");
    CHECK(gpu::default_entry_point(gpu::shader_stage::mesh) == "ms_main");

    const std::optional<gpu::shader_reflection> reflection = gpu::reflect_spirv(compile(gpu::shader_stage::mesh));
    REQUIRE(reflection.has_value());
    REQUIRE(reflection->bindings.size() == 1);
    CHECK(reflection->bindings[0].binding == 1);
    CHECK(reflection->push_constant_bytes == 4);

    const gpu::reflected_stage stage{gpu::shader_stage::mesh, &*reflection};
    const gpu::bind_group_layout_descriptor mesh_layout = positions_layout(gpu::shader_stages_mesh);
    const gpu::bind_group_layout_descriptor vertex_layout = positions_layout(gpu::shader_stages_vertex);
    const std::vector<const gpu::bind_group_layout_descriptor*> mesh_groups{&mesh_layout};
    const std::vector<const gpu::bind_group_layout_descriptor*> vertex_groups{&vertex_layout};
    CHECK(gpu::check_pipeline_bindings(std::span<const gpu::reflected_stage>{&stage, 1}, mesh_groups, 128).empty());
    CHECK_FALSE(
        gpu::check_pipeline_bindings(std::span<const gpu::reflected_stage>{&stage, 1}, vertex_groups, 128).empty());
}

TEST_CASE("mesh pipeline: a device builds a mesh pipeline only when it has mesh shaders" *
          doctest::skip(!gpu::has_shader_compiler))
{
    rendering_engine::gpu::backend::null::null_device device;
    gpu::pipeline_descriptor descriptor{};
    descriptor.task_shader = create_module(device, gpu::shader_stage::task);
    descriptor.mesh_shader = create_module(device, gpu::shader_stage::mesh);
    descriptor.fragment_shader = create_module(device, gpu::shader_stage::fragment);
    descriptor.bind_group_layouts.push_back(device.create_bind_group_layout(positions_layout(gpu::shader_stages_mesh)));
    descriptor.push_constant_ranges.push_back(gpu::push_constant_range{gpu::shader_stages_mesh, 0, 4});

    CHECK_FALSE(device.create_pipeline(descriptor).valid());
    device.set_mesh_shaders(true);
    CHECK(device.create_pipeline(descriptor).valid());

    gpu::pipeline_descriptor wrong_stage = descriptor;
    wrong_stage.bind_group_layouts.back() =
        device.create_bind_group_layout(positions_layout(gpu::shader_stages_vertex));
    CHECK_FALSE(device.create_pipeline(wrong_stage).valid());
}
