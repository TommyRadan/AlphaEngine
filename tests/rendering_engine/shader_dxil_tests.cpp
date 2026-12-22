// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_dxil_rewrite.hpp>
#include <rendering_engine/gpu/shader_library.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // "DXBC", the first word of a DXIL container.
    constexpr uint32_t dxil_magic = 0x43425844u;

    bool contains(std::string_view text, std::string_view part)
    {
        return text.find(part) != std::string_view::npos;
    }
} // namespace

TEST_CASE("dxil rewrite: a binding becomes the register of its class in its group's space")
{
    const gpu::dxil_rewrite_result result =
        gpu::rewrite_for_dxil("[[vk::binding(0, 0)]] Texture2D sceneColor;\n"
                              "[[vk::binding(0 + 32, 0)]] SamplerState sceneColor_sampler;\n"
                              "[[vk::binding(1, 2)]] ConstantBuffer<Tonemap> u_tonemap;\n"
                              "[[vk::binding(1, 1)]] StructuredBuffer<DrawData> u_draws;\n"
                              "[[vk::binding(3, 0)]] [[vk::image_format(\"r32f\")]] RWTexture2D<float> target;\n"
                              "[[vk::binding((2 * 3), 1)]] globallycoherent RWStructuredBuffer<uint> counts ;\n",
                              gpu::shader_stage::fragment);
    CHECK(result.error.empty());
    CHECK(contains(result.source, "Texture2D sceneColor : register(t0, space0);"));
    CHECK(contains(result.source, "SamplerState sceneColor_sampler : register(s32, space0);"));
    CHECK(contains(result.source, "ConstantBuffer<Tonemap> u_tonemap : register(b1, space2);"));
    CHECK(contains(result.source, "StructuredBuffer<DrawData> u_draws : register(t1, space1);"));
    CHECK(contains(result.source, "RWTexture2D<float> target : register(u3, space0);"));
    CHECK(contains(result.source, "globallycoherent RWStructuredBuffer<uint> counts : register(u6, space1) ;"));
    CHECK_FALSE(contains(result.source, "vk::"));
}

TEST_CASE("dxil rewrite: push constants, bindless tables and binding errors")
{
    const gpu::dxil_rewrite_result pushed = gpu::rewrite_for_dxil(
        "[[vk::push_constant]] ConstantBuffer<DrawIndex> u_draw_index;\n", gpu::shader_stage::vertex);
    CHECK(contains(pushed.source, "ConstantBuffer<DrawIndex> u_draw_index : register(b0, space8);"));

    const gpu::dxil_rewrite_result bindless =
        gpu::rewrite_for_dxil("[[vk::binding(0, 3)]] Texture2D bindless_textures_2d[];\n"
                              "[[vk::binding(0, 3)]] TextureCube bindless_textures_cube[];\n"
                              "[[vk::binding(1, 3)]] SamplerState bindless_samplers[];\n",
                              gpu::shader_stage::fragment);
    CHECK(bindless.error.empty());
    CHECK(contains(bindless.source, "Texture2D bindless_textures_2d[] : register(t0, space16);"));
    CHECK(contains(bindless.source, "TextureCube bindless_textures_cube[] : register(t0, space18);"));
    CHECK(contains(bindless.source, "SamplerState bindless_samplers[] : register(s0, space20);"));

    const gpu::dxil_rewrite_result bad =
        gpu::rewrite_for_dxil("[[vk::binding(BINDING_DRAWS, 1)]] Texture2D t;\n", gpu::shader_stage::fragment);
    CHECK_FALSE(bad.error.empty());
}

TEST_CASE("dxil rewrite: locations name the semantics, and a vertex stage's instance ID becomes an attribute")
{
    const std::string_view source = "struct vertex_input\n"
                                    "{\n"
                                    "    [[vk::location(0)]] float3 position : POSITION;\n"
                                    "    [[vk::location(2)]] float3 normal : NORMAL;\n"
                                    "    uint instance : SV_InstanceID;\n"
                                    "};\n"
                                    "struct output\n"
                                    "{\n"
                                    "    [[vk::location(0)]] float4 color : SV_Target0;\n"
                                    "};\n";
    const gpu::dxil_rewrite_result vertex = gpu::rewrite_for_dxil(source, gpu::shader_stage::vertex);
    CHECK(contains(vertex.source, "float3 position : LOC0;"));
    CHECK(contains(vertex.source, "float3 normal : LOC2;"));
    CHECK(contains(vertex.source, "uint instance : AE_INSTANCE_INDEX;"));
    CHECK(contains(vertex.source, "float4 color : SV_Target0;"));

    const gpu::dxil_rewrite_result fragment = gpu::rewrite_for_dxil(source, gpu::shader_stage::fragment);
    CHECK(contains(fragment.source, "uint instance : SV_InstanceID;"));
}

TEST_CASE("dxil rewrite: a point-sprite coordinate parameter becomes the pixel's centre")
{
    const gpu::dxil_rewrite_result result = gpu::rewrite_for_dxil(
        "float4 ps_main(fragment_input input, [[vk::ext_decorate(11, 16)]] float2 pointCoord : POINT_COORD) : "
        "SV_Target0\n{\n    return float4(pointCoord, 0, 1);\n}\n",
        gpu::shader_stage::fragment);
    CHECK(result.error.empty());
    CHECK(contains(result.source, "#define pointCoord float2(0.5, 0.5)"));
    CHECK(contains(result.source, "float4 ps_main(fragment_input input) : SV_Target0"));
    CHECK_FALSE(contains(result.source, "POINT_COORD"));
}

TEST_CASE("dxil rewrite: a shader that traces rays inline is told apart by its identifiers")
{
    CHECK(gpu::dxil_needs_ray_query("RayQuery<RAY_FLAG_NONE> q;"));
    CHECK(gpu::dxil_needs_ray_query("RaytracingAccelerationStructure scene : register(t0, space0);"));
    CHECK_FALSE(gpu::dxil_needs_ray_query("float4 ps_main() : SV_Target0 { return 1; }"));
    // Part of a longer identifier is not the type.
    CHECK_FALSE(gpu::dxil_needs_ray_query("uint my_RayQuery_count; uint RayQuery2;"));
}

TEST_CASE("dxil: a compute shader with an inline ray query compiles for shader model 6.5" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const std::string source = "[[vk::binding(0, 1)]] RaytracingAccelerationStructure scene;\n"
                               "[[vk::binding(1, 1)]] RWStructuredBuffer<uint> hits;\n"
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
    const gpu::dxil_rewrite_result rewritten = gpu::rewrite_for_dxil(source, gpu::shader_stage::compute);
    REQUIRE(rewritten.error.empty());
    // The structure is a shader resource in its group's space.
    CHECK(contains(rewritten.source, "register(t0, space1)"));

    gpu::shader_compile_options options{};
    const std::vector<uint32_t> code =
        gpu::compile_hlsl(source, gpu::shader_stage::compute, options, gpu::shader_target::dxil);
    REQUIRE_FALSE(code.empty());
    CHECK(code[0] == dxil_magic);
}

TEST_CASE("dxil: every library variant the build precompiles compiles to DXIL" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // shaders/variants.json, the variants a Release build precompiles,
    // covers every pass and material: each library one must compile for
    // Direct3D 12 as it does for Vulkan.
    const std::filesystem::path manifest = std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "shaders" / "variants.json";
    std::ifstream in{manifest};
    REQUIRE(in);
    const nlohmann::json json = nlohmann::json::parse(in);
    size_t compiled = 0;
    for (const nlohmann::json& entry : json.at("variants"))
    {
        const std::string path = entry.at("path").get<std::string>();
        if (!gpu::shader_library::contains(path))
        {
            // An asset shader of a project's content.
            continue;
        }
        const std::optional<gpu::shader_stage> stage =
            gpu::shader_stage_from_name(entry.at("stage").get<std::string>());
        REQUIRE(stage.has_value());
        gpu::shader_defines defines;
        for (const nlohmann::json& pair : entry.at("defines"))
        {
            defines.emplace_back(pair.at(0).get<std::string>(), pair.at(1).get<std::string>());
        }
        INFO(path << " " << entry.at("stage").get<std::string>() << " " << entry.at("defines").dump());
        const std::vector<uint32_t> dxil = gpu::compile_library_shader(path, *stage, defines, gpu::shader_target::dxil);
        REQUIRE_FALSE(dxil.empty());
        CHECK(dxil.front() == dxil_magic);
        ++compiled;
    }
    CHECK(compiled > 0);
}

TEST_CASE("dxil: a task and a mesh stage compile to DXIL, their varyings named by location" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // A task stage that launches one mesh workgroup, and a mesh stage that
    // writes one triangle from a storage buffer and a pushed index for the
    // fragment stage to read by location.
    constexpr std::string_view source = R"(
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

float4 ps_main([[vk::location(0)]] float3 colour : COLOR) : SV_Target0
{
    return float4(colour, 1.0);
}
)";
    const gpu::dxil_rewrite_result mesh = gpu::rewrite_for_dxil(source, gpu::shader_stage::mesh);
    CHECK(mesh.error.empty());
    CHECK(contains(mesh.source, "float3 colour : LOC0;"));
    CHECK(contains(mesh.source, "float4 position : SV_Position;"));
    CHECK(contains(mesh.source, "ConstantBuffer<push> u_push : register(b0, space8);"));
    CHECK(contains(mesh.source, "StructuredBuffer<float4> positions : register(t1, space0);"));

    for (const gpu::shader_stage stage :
         {gpu::shader_stage::task, gpu::shader_stage::mesh, gpu::shader_stage::fragment})
    {
        INFO(gpu::shader_stage_name(stage));
        const std::vector<uint32_t> dxil =
            gpu::compile_hlsl(source, stage, gpu::shader_compile_options{}, gpu::shader_target::dxil);
        REQUIRE_FALSE(dxil.empty());
        CHECK(dxil.front() == dxil_magic);
    }
}

TEST_CASE("dxil: a DXIL compile defines that the vertex index leaves out the base vertex, and a SPIR-V one does not" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // Direct3D 12's SV_VertexID of an indexed draw leaves out the base
    // vertex, Vulkan's counts it: a stage that hands on a vertex index of
    // its own (a mesh stage's to the baked lighting) follows the define.
    const std::string name{gpu::dxil_vertex_index_define};
    const std::string dxil_only = "#ifndef " + name + "\n#error the DXIL compile defines it\n#endif\n" +
                                  "[numthreads(1, 1, 1)]\nvoid cs_main() {}\n";
    const std::string spirv_only = "#ifdef " + name + "\n#error the SPIR-V compile leaves it undefined\n#endif\n" +
                                   "[numthreads(1, 1, 1)]\nvoid cs_main() {}\n";
    const std::vector<uint32_t> dxil = gpu::compile_hlsl(
        dxil_only, gpu::shader_stage::compute, gpu::shader_compile_options{}, gpu::shader_target::dxil);
    REQUIRE_FALSE(dxil.empty());
    CHECK(dxil.front() == dxil_magic);
    const std::vector<uint32_t> spirv = gpu::compile_hlsl(
        spirv_only, gpu::shader_stage::compute, gpu::shader_compile_options{}, gpu::shader_target::spirv);
    CHECK_FALSE(spirv.empty());
}
