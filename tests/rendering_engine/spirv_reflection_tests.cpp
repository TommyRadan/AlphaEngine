// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    gpu::shader_reflection reflect(std::string_view source, gpu::shader_stage stage)
    {
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        const std::vector<uint32_t> spirv = gpu::compile_hlsl_to_spirv(source, stage, gpu::shader_compile_options{});
        const std::optional<gpu::shader_reflection> reflection = gpu::reflect_spirv(spirv);
        REQUIRE(reflection.has_value());
        return *reflection;
    }

    // The binding of the sampler of the texture at binding 4.
    const std::string albedo_sampler_binding = std::to_string(gpu::sampler_binding(4));

    // A fragment stage reading a constant buffer (group 0, binding 0), a
    // texture and its sampler (group 1, binding 4 and its sampler binding),
    // a storage buffer (group 1, binding 2) and four bytes of push constants.
    const std::string material_source =
        "struct block { float4 tint; };\n"
        "struct push { uint index; };\n"
        "[[vk::binding(0, 0)]] ConstantBuffer<block> u_block;\n"
        "[[vk::binding(4, 1)]] Texture2D albedo;\n"
        "[[vk::binding(" +
        albedo_sampler_binding +
        ", 1)]] SamplerState albedo_sampler;\n"
        "[[vk::binding(2, 1)]] StructuredBuffer<float4> colours;\n"
        "[[vk::push_constant]] ConstantBuffer<push> u_push;\n"
        "float4 ps_main(float2 uv : TEXCOORD0) : SV_Target0\n"
        "{\n"
        "    return u_block.tint * albedo.Sample(albedo_sampler, uv) * colours[u_push.index];\n"
        "}\n";

    gpu::bind_group_layout_descriptor layout(std::vector<gpu::bind_group_layout_entry> entries)
    {
        gpu::bind_group_layout_descriptor descriptor;
        descriptor.entries = std::move(entries);
        return descriptor;
    }

    gpu::bind_group_layout_entry entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry e{};
        e.binding = binding;
        e.kind = kind;
        return e;
    }

    std::string check(const gpu::shader_reflection& reflection,
                      gpu::shader_stage stage,
                      const std::vector<const gpu::bind_group_layout_descriptor*>& groups,
                      uint32_t push_constant_bytes = 128)
    {
        const gpu::reflected_stage reflected{stage, &reflection};
        return gpu::check_pipeline_bindings(
            std::span<const gpu::reflected_stage>{&reflected, 1}, groups, push_constant_bytes);
    }
} // namespace

TEST_CASE("spirv reflection: a module's bindings come back with their groups, numbers, kinds and names" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const gpu::shader_reflection reflection = reflect(material_source, gpu::shader_stage::fragment);
    REQUIRE(reflection.bindings.size() == 4);
    CHECK(reflection.bindings[0].group == 0);
    CHECK(reflection.bindings[0].binding == 0);
    CHECK(reflection.bindings[0].kind == gpu::reflected_kind::uniform_buffer);
    CHECK(reflection.bindings[0].name == "u_block");
    CHECK(reflection.bindings[1].binding == 2);
    CHECK(reflection.bindings[1].kind == gpu::reflected_kind::storage_buffer);
    CHECK(reflection.bindings[2].binding == 4);
    CHECK(reflection.bindings[2].kind == gpu::reflected_kind::texture);
    CHECK(reflection.bindings[3].binding == gpu::sampler_binding(4));
    CHECK(reflection.bindings[3].kind == gpu::reflected_kind::sampler);
    CHECK(reflection.push_constant_bytes == 4);
}

TEST_CASE("spirv reflection: storage images, writable buffers and bindless arrays are told apart" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const gpu::shader_reflection reflection =
        reflect("[[vk::binding(0, 0)]] [[vk::image_format(\"rgba16f\")]] RWTexture2D<float4> target;\n"
                "[[vk::binding(1, 0)]] RWStructuredBuffer<uint> counts;\n"
                "[[vk::binding(0, 3)]] Texture2D table[];\n"
                "[[vk::binding(1, 3)]] SamplerState samplers[];\n"
                "[numthreads(8, 8, 1)]\n"
                "void cs_main(uint3 id : SV_DispatchThreadID)\n"
                "{\n"
                "    target[id.xy] = table[NonUniformResourceIndex(id.x)].SampleLevel(samplers[id.y], 0.5, 0.0);\n"
                "    counts[id.x] = 1u;\n"
                "}\n",
                gpu::shader_stage::compute);
    REQUIRE(reflection.bindings.size() == 4);
    CHECK(reflection.bindings[0].kind == gpu::reflected_kind::storage_texture);
    CHECK(reflection.bindings[1].kind == gpu::reflected_kind::storage_buffer);
    CHECK(reflection.bindings[2].group == 3);
    CHECK(reflection.bindings[2].kind == gpu::reflected_kind::texture);
    CHECK(reflection.bindings[3].kind == gpu::reflected_kind::sampler);
}

TEST_CASE("spirv reflection: a vertex stage's inputs come back at every location they take" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // The UV at location 1 is never read, so the compiler drops it; the
    // matrix takes a location per column and the array one per element,
    // and the instance index is a built-in with no location.
    const gpu::shader_reflection reflection =
        reflect("struct vertex_input\n"
                "{\n"
                "    [[vk::location(0)]] float3 position : POSITION;\n"
                "    [[vk::location(1)]] float2 uv : TEXCOORD0;\n"
                "    [[vk::location(2)]] float3 normal : NORMAL;\n"
                "    [[vk::location(3)]] float4x4 model : MODEL;\n"
                "    [[vk::location(8)]] float2 offsets[2] : OFFSETS;\n"
                "    uint instance : SV_InstanceID;\n"
                "};\n"
                "float4 vs_main(vertex_input input) : SV_Position\n"
                "{\n"
                "    float4 p = float4(input.position + input.normal, float(input.instance));\n"
                "    return mul(input.model, p) + input.offsets[1].xyxy;\n"
                "}\n",
                gpu::shader_stage::vertex);
    CHECK(reflection.input_locations == std::vector<uint32_t>{0, 2, 3, 4, 5, 6, 8, 9});
    CHECK(reflection.bindings.empty());
}

TEST_CASE("spirv reflection: an acceleration structure a ray query traces is reflected and checked by kind" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const std::string source = "[[vk::binding(0, 0)]] RaytracingAccelerationStructure scene;\n"
                               "[[vk::binding(1, 0)]] RWStructuredBuffer<uint> hits;\n"
                               "[numthreads(1, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)\n"
                               "{\n"
                               "    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;\n"
                               "    RayDesc ray;\n"
                               "    ray.Origin = float3(0, 0, -1);\n"
                               "    ray.Direction = float3(0, 0, 1);\n"
                               "    ray.TMin = 0;\n"
                               "    ray.TMax = 10;\n"
                               "    query.TraceRayInline(scene, 0, 0xff, ray);\n"
                               "    query.Proceed();\n"
                               "    hits[id.x] = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 1u : 0u;\n"
                               "}\n";
    const gpu::shader_reflection reflection = reflect(source, gpu::shader_stage::compute);
    REQUIRE(reflection.bindings.size() == 2);
    CHECK(reflection.bindings[0].binding == 0);
    CHECK(reflection.bindings[0].kind == gpu::reflected_kind::acceleration_structure);
    CHECK(reflection.bindings[1].kind == gpu::reflected_kind::storage_buffer);

    gpu::bind_group_layout_entry structure = entry(0, gpu::binding_kind::acceleration_structure);
    gpu::bind_group_layout_entry results = entry(1, gpu::binding_kind::storage_buffer);
    structure.stages = gpu::shader_stages_compute;
    results.stages = structure.stages;
    const gpu::bind_group_layout_descriptor matching = layout({structure, results});
    CHECK(check(reflection, gpu::shader_stage::compute, {&matching}).empty());

    gpu::bind_group_layout_entry wrong = entry(0, gpu::binding_kind::storage_buffer);
    wrong.stages = structure.stages;
    const gpu::bind_group_layout_descriptor mismatched = layout({wrong, results});
    CHECK(check(reflection, gpu::shader_stage::compute, {&mismatched}).find("an acceleration structure") !=
          std::string::npos);
}

TEST_CASE("spirv reflection: a module that is not SPIR-V is not reflected")
{
    CHECK_FALSE(gpu::reflect_spirv(std::vector<uint32_t>{1u, 2u, 3u, 4u, 5u, 6u}).has_value());
    CHECK_FALSE(gpu::reflect_spirv(std::vector<uint32_t>{}).has_value());
}

TEST_CASE("spirv reflection: layouts that declare what the stage binds pass the check" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const gpu::shader_reflection reflection = reflect(material_source, gpu::shader_stage::fragment);
    const gpu::bind_group_layout_descriptor frame = layout({entry(0, gpu::binding_kind::uniform_buffer)});
    const gpu::bind_group_layout_descriptor material =
        layout({entry(2, gpu::binding_kind::storage_buffer), entry(4, gpu::binding_kind::texture)});
    CHECK(check(reflection, gpu::shader_stage::fragment, {&frame, &material}).empty());
}

TEST_CASE("spirv reflection: every mismatch between a stage and its layouts is named" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const gpu::shader_reflection reflection = reflect(material_source, gpu::shader_stage::fragment);
    const gpu::bind_group_layout_descriptor frame = layout({entry(0, gpu::binding_kind::uniform_buffer)});

    SUBCASE("a group with no layout")
    {
        const std::string problems = check(reflection, gpu::shader_stage::fragment, {&frame});
        CHECK(problems.find(
                  "'albedo' (group 1, binding 4, a texture) is in a group the pipeline declares no layout for") !=
              std::string::npos);
    }
    SUBCASE("a binding the layout leaves out")
    {
        const gpu::bind_group_layout_descriptor material = layout({entry(4, gpu::binding_kind::texture)});
        const std::string problems = check(reflection, gpu::shader_stage::fragment, {&frame, &material});
        CHECK(problems.find("'colours' (group 1, binding 2, a storage buffer) is not in its group's layout") !=
              std::string::npos);
    }
    SUBCASE("a binding of another kind")
    {
        const gpu::bind_group_layout_descriptor material =
            layout({entry(2, gpu::binding_kind::uniform_buffer), entry(4, gpu::binding_kind::texture)});
        const std::string problems = check(reflection, gpu::shader_stage::fragment, {&frame, &material});
        CHECK(problems.find("is declared as a uniform buffer by the layout") != std::string::npos);
    }
    SUBCASE("a binding not marked for the stage")
    {
        gpu::bind_group_layout_entry vertex_only = entry(4, gpu::binding_kind::texture);
        vertex_only.stages = gpu::shader_stages_vertex;
        const gpu::bind_group_layout_descriptor material =
            layout({entry(2, gpu::binding_kind::storage_buffer), vertex_only});
        const std::string problems = check(reflection, gpu::shader_stage::fragment, {&frame, &material});
        CHECK(problems.find("'albedo' (group 1, binding 4, a texture) is not marked for the stage") !=
              std::string::npos);
    }
    SUBCASE("a sampler whose slot is not a texture")
    {
        const gpu::bind_group_layout_descriptor material =
            layout({entry(2, gpu::binding_kind::storage_buffer), entry(4, gpu::binding_kind::storage_texture)});
        const std::string problems = check(reflection, gpu::shader_stage::fragment, {&frame, &material});
        CHECK(problems.find("'albedo_sampler' (group 1, binding " + albedo_sampler_binding +
                            ", a sampler) is the sampler binding of a slot the "
                            "layout declares as a storage texture, not a texture") != std::string::npos);
    }
    SUBCASE("push constants past the pipeline's")
    {
        const gpu::bind_group_layout_descriptor material =
            layout({entry(2, gpu::binding_kind::storage_buffer), entry(4, gpu::binding_kind::texture)});
        const std::string problems = check(reflection, gpu::shader_stage::fragment, {&frame, &material}, 0);
        CHECK(problems.find("reads 4 bytes of push constants, past the pipeline's 0") != std::string::npos);
    }
}

TEST_CASE("spirv reflection: a texture at the top binding number and its sampler pair up and pass the check" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const uint32_t top = gpu::max_binding_number - 1;
    const std::string source = "[[vk::binding(" + std::to_string(top) + ", 2)]] Texture2D top_map;\n" +
                               "[[vk::binding(" + std::to_string(gpu::sampler_binding(top)) +
                               ", 2)]] SamplerState top_map_sampler;\n"
                               "float4 ps_main(float2 uv : TEXCOORD0) : SV_Target0\n"
                               "{\n"
                               "    return top_map.Sample(top_map_sampler, uv);\n"
                               "}\n";
    const gpu::shader_reflection reflection = reflect(source, gpu::shader_stage::fragment);
    REQUIRE(reflection.bindings.size() == 2);
    CHECK(reflection.bindings[0].binding == top);
    CHECK(reflection.bindings[1].binding == gpu::sampler_binding(top));
    CHECK(reflection.bindings[1].binding == 2 * gpu::max_binding_number - 1);
    const gpu::bind_group_layout_descriptor empty;
    const gpu::bind_group_layout_descriptor materials = layout({entry(top, gpu::binding_kind::texture)});
    CHECK(check(reflection, gpu::shader_stage::fragment, {&empty, &empty, &materials}).empty());
}

TEST_CASE("spirv reflection: a texture read through another slot's sampler passes, its own sampler does not" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // albedo has its own sampler; detail is read through albedo's.
    const std::string shared_source =
        "[[vk::binding(4, 1)]] Texture2D albedo;\n"
        "[[vk::binding(" +
        std::to_string(gpu::sampler_binding(4)) +
        ", 1)]] SamplerState albedo_sampler;\n"
        "[[vk::binding(6, 1)]] Texture2D detail;\n"
        "float4 ps_main(float2 uv : TEXCOORD0) : SV_Target0\n"
        "{\n"
        "    return albedo.Sample(albedo_sampler, uv) * detail.Sample(albedo_sampler, uv);\n"
        "}\n";
    gpu::bind_group_layout_entry detail = entry(6, gpu::binding_kind::texture);
    detail.own_sampler = false;
    const gpu::bind_group_layout_descriptor material = layout({entry(4, gpu::binding_kind::texture), detail});
    const gpu::shader_reflection shared = reflect(shared_source, gpu::shader_stage::fragment);
    CHECK(check(shared, gpu::shader_stage::fragment, {nullptr, &material}).empty());

    // A shader that declares detail's sampler binding all the same.
    const std::string own_source = "[[vk::binding(6, 1)]] Texture2D detail;\n"
                                   "[[vk::binding(" +
                                   std::to_string(gpu::sampler_binding(6)) +
                                   ", 1)]] SamplerState detail_sampler;\n"
                                   "float4 ps_main(float2 uv : TEXCOORD0) : SV_Target0\n"
                                   "{\n"
                                   "    return detail.Sample(detail_sampler, uv);\n"
                                   "}\n";
    const gpu::shader_reflection own = reflect(own_source, gpu::shader_stage::fragment);
    const std::string problems = check(own, gpu::shader_stage::fragment, {nullptr, &material});
    CHECK(problems.find("'detail_sampler' (group 1, binding " + std::to_string(gpu::sampler_binding(6)) +
                        ", a sampler) is the sampler binding of a texture slot the layout gives no sampler of its "
                        "own") != std::string::npos);
}
