// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>

#if defined(_WIN32)
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include <rendering_engine/gpu/shader_compiler_dxc.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#endif

namespace
{
    namespace gpu = rendering_engine::gpu;

    // A DXIL container header of @p words words with nothing in its parts:
    // "DXBC", a zero digest, version 1.0, the size in bytes, no part.
    std::vector<uint32_t> fake_container(uint32_t words)
    {
        std::vector<uint32_t> code(words, 0u);
        code[0] = 0x43425844u;
        code[5] = 1u;
        code[6] = words * 4u;
        return code;
    }

    gpu::dxil_reflection sample_reflection()
    {
        gpu::dxil_reflection reflection;
        reflection.instance_index = true;
        reflection.bindings = {
            {0, 1, gpu::dxil_register_class::cbv, 0, false},
            {1, 2, gpu::dxil_register_class::srv, 48, false},
            {1, 3, gpu::dxil_register_class::uav, 0, true},
            {3, 0, gpu::dxil_register_class::sampler, 0, false},
        };
        return reflection;
    }
} // namespace

TEST_CASE("dxil reflection: a container alone splits into itself and no reflection")
{
    const std::vector<uint32_t> code = fake_container(10);
    const std::optional<gpu::dxil_code> split = gpu::split_dxil_code(code);
    REQUIRE(split.has_value());
    CHECK(split->container.size() == code.size());
    CHECK(split->container.data() == code.data());
    CHECK_FALSE(split->reflection.has_value());
}

TEST_CASE("dxil reflection: an appended record reads back as written, after the container unchanged")
{
    const std::vector<uint32_t> container = fake_container(12);
    std::vector<uint32_t> code = container;
    gpu::append_dxil_reflection(code, sample_reflection());
    const std::optional<gpu::dxil_code> split = gpu::split_dxil_code(code);
    REQUIRE(split.has_value());
    CHECK(std::ranges::equal(split->container, container));
    REQUIRE(split->reflection.has_value());
    CHECK(*split->reflection == sample_reflection());

    std::vector<uint32_t> empty = container;
    gpu::append_dxil_reflection(empty, gpu::dxil_reflection{});
    const std::optional<gpu::dxil_code> none = gpu::split_dxil_code(empty);
    REQUIRE(none.has_value());
    REQUIRE(none->reflection.has_value());
    CHECK(none->reflection->bindings.empty());
    CHECK_FALSE(none->reflection->instance_index);
}

TEST_CASE("dxil reflection: code that is not a container, or a record that is malformed, does not split")
{
    CHECK_FALSE(gpu::split_dxil_code(std::vector<uint32_t>{}).has_value());
    // SPIR-V's magic.
    std::vector<uint32_t> spirv = fake_container(10);
    spirv[0] = 0x07230203u;
    CHECK_FALSE(gpu::split_dxil_code(spirv).has_value());
    // A container larger than the code, or not of whole words.
    std::vector<uint32_t> truncated = fake_container(10);
    truncated.resize(9);
    CHECK_FALSE(gpu::split_dxil_code(truncated).has_value());
    std::vector<uint32_t> odd = fake_container(10);
    odd[6] = 38;
    CHECK_FALSE(gpu::split_dxil_code(odd).has_value());

    std::vector<uint32_t> code = fake_container(10);
    gpu::append_dxil_reflection(code, sample_reflection());
    const std::size_t record = 10;
    {
        std::vector<uint32_t> bad = code;
        bad[record] = 0u;
        CHECK_FALSE(gpu::split_dxil_code(bad).has_value());
    }
    {
        std::vector<uint32_t> bad = code;
        bad[record + 1] = gpu::dxil_reflection_version + 1;
        CHECK_FALSE(gpu::split_dxil_code(bad).has_value());
    }
    {
        std::vector<uint32_t> bad = code;
        bad.pop_back();
        CHECK_FALSE(gpu::split_dxil_code(bad).has_value());
    }
    {
        std::vector<uint32_t> bad = code;
        bad[record + 3] += 1;
        CHECK_FALSE(gpu::split_dxil_code(bad).has_value());
    }
    {
        // A register class past the sampler.
        std::vector<uint32_t> bad = code;
        bad[record + 4 + 2] = 7u;
        CHECK_FALSE(gpu::split_dxil_code(bad).has_value());
    }
}

TEST_CASE("dxil reflection: a vertex stage's input signature names every location it declares" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // Unlike SPIR-V, the signature keeps the UV the stage never reads; the
    // matrix takes a location per row and the array one per element, and
    // the instance index, which the compile turns into an attribute of its
    // own semantic, is left out.
    gpu::shader_compile_options options;
    options.name = "input_signature_test.hlsl";
    const std::vector<uint32_t> container =
        gpu::compile_hlsl("struct vertex_input\n"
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
                          gpu::shader_stage::vertex,
                          options,
                          gpu::shader_target::dxil);
    const std::optional<std::vector<uint32_t>> locations = gpu::dxil_input_locations(container);
    REQUIRE(locations.has_value());
    CHECK(*locations == std::vector<uint32_t>{0, 1, 2, 3, 4, 5, 6, 8, 9});

    const std::vector<uint32_t> fullscreen = gpu::compile_hlsl(
        "float4 vs_main(uint id : SV_VertexID) : SV_Position\n{\n    return float4(float(id), 0, 0, 1);\n}\n",
        gpu::shader_stage::vertex,
        options,
        gpu::shader_target::dxil);
    const std::optional<std::vector<uint32_t>> none = gpu::dxil_input_locations(fullscreen);
    REQUIRE(none.has_value());
    CHECK(none->empty());
}

TEST_CASE("dxil reflection: a container without a well-formed input signature names no locations")
{
    // No parts at all, code that is not a container, and a container
    // larger than the code.
    CHECK_FALSE(gpu::dxil_input_locations(fake_container(10)).has_value());
    std::vector<uint32_t> spirv = fake_container(10);
    spirv[0] = 0x07230203u;
    CHECK_FALSE(gpu::dxil_input_locations(spirv).has_value());
    std::vector<uint32_t> truncated = fake_container(10);
    truncated.resize(9);
    CHECK_FALSE(gpu::dxil_input_locations(truncated).has_value());

    // One input signature part of one element whose semantic name lies
    // past the part's end.
    std::vector<uint32_t> code = fake_container(9 + 2 + 2 + 8);
    code[7] = 1u;
    code[8] = 9u * 4u;
    code[9] = 0x31475349u;
    code[10] = (2u + 8u) * 4u;
    code[11] = 1u;
    code[12] = 8u;
    code[13 + 1] = 400u;
    CHECK_FALSE(gpu::dxil_input_locations(code).has_value());
    // The same element named "LOC" at index 5 reads back.
    code.push_back(0x00434f4cu);
    code[6] = static_cast<uint32_t>(code.size() * 4u);
    code[10] += 4u;
    code[13 + 1] = (2u + 8u) * 4u;
    code[13 + 2] = 5u;
    const std::optional<std::vector<uint32_t>> one = gpu::dxil_input_locations(code);
    REQUIRE(one.has_value());
    CHECK(*one == std::vector<uint32_t>{5});
}

#if defined(_WIN32)
namespace
{
    gpu::dxil_reflection reflect(const std::vector<uint32_t>& code)
    {
        gpu::dxil_reflection reflection;
        REQUIRE(gpu::detail::reflect_dxil(code, reflection));
        return reflection;
    }

    bool binds(const gpu::dxil_reflection& reflection, const gpu::dxil_binding& binding)
    {
        return std::ranges::find(reflection.bindings, binding) != reflection.bindings.end();
    }
} // namespace

TEST_CASE("dxil reflection: DXC's reflection names each resource's register, class and view" *
          doctest::skip(!gpu::has_shader_compiler))
{
    gpu::shader_compile_options options;
    options.name = "reflection_test.hlsl";
    const std::vector<uint32_t> compute = gpu::compile_hlsl(
        "struct item { float4 value; };\n"
        "struct constants_block { float4 tint; };\n"
        "[[vk::binding(0, 0)]] ConstantBuffer<constants_block> constants;\n"
        "[[vk::binding(1, 0)]] StructuredBuffer<item> items;\n"
        "[[vk::binding(2, 1)]] RWByteAddressBuffer output;\n"
        "[[vk::binding(3, 1)]] Texture2D<float4> image;\n"
        "[[vk::binding(4, 1)]] SamplerState image_sampler;\n"
        "[[vk::binding(5, 1)]] RWStructuredBuffer<item> results;\n"
        "[numthreads(1, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)\n"
        "{\n"
        "    float4 value = constants.tint + items[id.x].value + image.SampleLevel(image_sampler, float2(0, 0), 0);\n"
        "    output.Store4(id.x * 16, asuint(value));\n"
        "    results[id.x].value = value;\n"
        "}\n",
        gpu::shader_stage::compute,
        options,
        gpu::shader_target::dxil);
    const gpu::dxil_reflection reflection = reflect(compute);
    CHECK(reflection.bindings.size() == 6);
    CHECK(binds(reflection, {0, 0, gpu::dxil_register_class::cbv, 0, false}));
    CHECK(binds(reflection, {0, 1, gpu::dxil_register_class::srv, 16, false}));
    CHECK(binds(reflection, {1, 2, gpu::dxil_register_class::uav, 0, true}));
    CHECK(binds(reflection, {1, 3, gpu::dxil_register_class::srv, 0, false}));
    CHECK(binds(reflection, {1, 4, gpu::dxil_register_class::sampler, 0, false}));
    CHECK(binds(reflection, {1, 5, gpu::dxil_register_class::uav, 16, false}));
    CHECK_FALSE(reflection.instance_index);

    const std::vector<uint32_t> vertex =
        gpu::compile_hlsl("float4 vs_main(uint instance : SV_InstanceID) : SV_Position\n"
                          "{\n"
                          "    return float4(float(instance), 0, 0, 1);\n"
                          "}\n",
                          gpu::shader_stage::vertex,
                          options,
                          gpu::shader_target::dxil);
    CHECK(reflect(vertex).instance_index);
}

TEST_CASE("dxil reflection: every precompiled library variant carries what DXC reflects of it" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // shaders/variants.json, the variants a Release build precompiles: the
    // record alpha_shaderc appends to each reads back as DXC's reflection of
    // the container, which is what a tools build reflects at run time.
    const std::filesystem::path manifest = std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "shaders" / "variants.json";
    std::ifstream in{manifest};
    REQUIRE(in);
    const nlohmann::json json = nlohmann::json::parse(in);
    size_t checked = 0;
    for (const nlohmann::json& entry : json.at("variants"))
    {
        const std::string path = entry.at("path").get<std::string>();
        if (!gpu::shader_library::contains(path))
        {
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
        const std::vector<uint32_t> container =
            gpu::compile_library_shader(path, *stage, defines, gpu::shader_target::dxil);
        const gpu::dxil_reflection reflection = reflect(container);
        std::vector<uint32_t> code = container;
        gpu::append_dxil_reflection(code, reflection);
        const std::optional<gpu::dxil_code> split = gpu::split_dxil_code(code);
        REQUIRE(split.has_value());
        CHECK(std::ranges::equal(split->container, container));
        REQUIRE(split->reflection.has_value());
        CHECK(*split->reflection == reflection);
        gpu::dxil_reflection again;
        REQUIRE(gpu::detail::reflect_dxil(split->container, again));
        CHECK(again == reflection);
        ++checked;
    }
    CHECK(checked > 0);
}
#endif
