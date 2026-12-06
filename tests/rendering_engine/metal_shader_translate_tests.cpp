// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/metal/mtl_shader_translate.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace metal = rendering_engine::gpu::backend::metal;

    constexpr const char* k_fragment = R"(struct frame_block
{
    float4 tint;
};
[[vk::binding(0, 0)]] ConstantBuffer<frame_block> u_frame;
[[vk::binding(2, 1)]] Texture2D albedo;
[[vk::binding(66, 1)]] SamplerState albedo_sampler;
struct push_block
{
    float4 scale;
};
[[vk::push_constant]] ConstantBuffer<push_block> u_push;

float4 ps_main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    return albedo.Sample(albedo_sampler, uv) * u_frame.tint * u_push.scale;
}
)";

    constexpr const char* k_compute = R"([[vk::binding(1, 0)]] RWStructuredBuffer<uint> b_values;

[numthreads(8, 4, 1)]
void cs_main(uint3 id : SV_DispatchThreadID)
{
    b_values[id.x] = id.y;
}
)";

    std::vector<uint32_t> compile(const char* source, gpu::shader_stage stage)
    {
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        gpu::shader_compile_options options{};
        options.name = "metal_shader_translate_tests";
        return gpu::compile_hlsl_to_spirv(source, stage, options);
    }

    metal::argument_layout layout_of(std::vector<gpu::bind_group_layout_entry> entries)
    {
        gpu::bind_group_layout_descriptor descriptor{};
        descriptor.entries = std::move(entries);
        std::string error;
        std::optional<metal::argument_layout> layout = metal::make_argument_layout(descriptor, error);
        REQUIRE(layout.has_value());
        return *layout;
    }

    gpu::bind_group_layout_entry entry(uint32_t binding, gpu::binding_kind kind, bool dynamic = false)
    {
        gpu::bind_group_layout_entry result{};
        result.binding = binding;
        result.kind = kind;
        result.has_dynamic_offset = dynamic;
        return result;
    }
} // namespace

TEST_CASE("metal shaders: a fragment stage reads its groups as padded argument buffers")
{
    const std::vector<uint32_t> spirv = compile(k_fragment, gpu::shader_stage::fragment);
    REQUIRE_FALSE(spirv.empty());
    const metal::argument_layout frame = layout_of({entry(0, gpu::binding_kind::uniform_buffer, true)});
    const metal::argument_layout material =
        layout_of({entry(0, gpu::binding_kind::uniform_buffer), entry(2, gpu::binding_kind::texture)});
    const std::array<const metal::argument_layout*, gpu::max_bind_groups> groups{&frame, &material, nullptr, nullptr};

    std::string error;
    const std::optional<metal::msl_shader> shader =
        metal::translate_to_msl(spirv, gpu::shader_stage::fragment, groups, error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(shader->entry_point == "main0");
    // Group 1's unused uniform buffer is padded, so the texture is member 1
    // and its sampler member 2.
    CHECK(shader->source.find("[[id(1)]]") != std::string::npos);
    CHECK(shader->source.find("[[id(2)]]") != std::string::npos);
    CHECK(shader->source.find("[[buffer(1)]]") != std::string::npos);
    CHECK(shader->source.find("[[buffer(" + std::to_string(metal::push_constant_buffer_index) + ")]]") !=
          std::string::npos);
    CHECK(shader->source.find("[[buffer(" + std::to_string(metal::dynamic_offset_buffer_index) + ")]]") !=
          std::string::npos);
}

TEST_CASE("metal shaders: a stage reports the buffer indices its entry point takes")
{
    const std::vector<uint32_t> spirv = compile(k_fragment, gpu::shader_stage::fragment);
    REQUIRE_FALSE(spirv.empty());
    const metal::argument_layout frame = layout_of({entry(0, gpu::binding_kind::uniform_buffer, true)});
    const metal::argument_layout material =
        layout_of({entry(0, gpu::binding_kind::uniform_buffer), entry(2, gpu::binding_kind::texture)});
    const std::array<const metal::argument_layout*, gpu::max_bind_groups> groups{&frame, &material, nullptr, nullptr};

    std::string error;
    const std::optional<metal::msl_shader> shader =
        metal::translate_to_msl(spirv, gpu::shader_stage::fragment, groups, error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    // Both groups' argument buffers, the push constants and the offset table.
    CHECK(shader->buffer_indices == ((1u << 0) | (1u << 1) | (1u << metal::push_constant_buffer_index) |
                                     (1u << metal::dynamic_offset_buffer_index)));
}

TEST_CASE("metal shaders: the buffer indices are read from the entry point's parameters alone")
{
    const std::string source = "struct S { int a [[id(0)]]; };\n"
                               "static inline float helper(device float* x [[buffer(7)]]) { return x[0]; }\n"
                               "vertex out main0(in i [[stage_in]], const device S& s0 [[buffer(0)]],\n"
                               "    constant uint* offsets [[buffer(5)]], uint id [[instance_id]])\n"
                               "{\n}\n";
    CHECK(metal::msl_entry_buffer_indices(source, "main0") == ((1u << 0) | (1u << 5)));
    CHECK(metal::msl_entry_buffer_indices(source, "other") == 0u);
}

TEST_CASE("metal shaders: a stage that reads a group the pipeline does not name is refused")
{
    const std::vector<uint32_t> spirv = compile(k_fragment, gpu::shader_stage::fragment);
    const metal::argument_layout frame = layout_of({entry(0, gpu::binding_kind::uniform_buffer)});
    const std::array<const metal::argument_layout*, gpu::max_bind_groups> groups{&frame, nullptr, nullptr, nullptr};
    std::string error;
    CHECK_FALSE(metal::translate_to_msl(spirv, gpu::shader_stage::fragment, groups, error).has_value());
    CHECK(error.find("group 1") != std::string::npos);
}

TEST_CASE("metal shaders: a compute stage reports its threadgroup size")
{
    const std::vector<uint32_t> spirv = compile(k_compute, gpu::shader_stage::compute);
    const metal::argument_layout values = layout_of({entry(1, gpu::binding_kind::storage_buffer)});
    const std::array<const metal::argument_layout*, gpu::max_bind_groups> groups{&values, nullptr, nullptr, nullptr};
    std::string error;
    const std::optional<metal::msl_shader> shader =
        metal::translate_to_msl(spirv, gpu::shader_stage::compute, groups, error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(shader->workgroup_size == std::array<uint32_t, 3>{8, 4, 1});
    CHECK(shader->source.find("kernel void") != std::string::npos);
}
