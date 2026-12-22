// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <alpha/config.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/wgsl.hpp>

namespace
{
    using rendering_engine::gpu::wgsl_binding;
    using rendering_engine::gpu::wgsl_resource_kind;
    using rendering_engine::gpu::wgsl_sample_type;

    // A module in the shape Tint writes from the engine's SPIR-V: structs,
    // resources at module scope, push constants as var<immediate>, and a
    // function whose body declares locals.
    constexpr const char* k_module = R"(requires immediate_address_space;

struct view_data {
  view_projection : mat4x4f,
}

struct draw_index {
  /* @offset(0) */
  index : u32,
}

@group(0u) @binding(0u) var<uniform> u_view : view_data;

@group(1) @binding(2) var<storage, read> u_draws : array<vec4f>;

@group(1) @binding(3) var<storage, read_write> u_counts : array<atomic<u32>>;

// A comment that mentions var<uniform> and @group(9) @binding(9).
@group(2) @binding(0) var albedo : texture_2d<f32>;

@group(2) @binding(64) var albedo_sampler : sampler;

@group(2) @binding(1) var shadow_map : texture_depth_2d_array;

@group(2) @binding(65) var shadow_sampler : sampler_comparison;

@group(2) @binding(4) var ids : texture_2d<u32>;

@group(2) @binding(5) var environment : texture_cube<f32>;

@binding(6) @group(2) var target_image : texture_storage_2d<rgba16float, write>;

@group(2) @binding(7) var volume : texture_3d<i32>;

var<immediate> u_draw_index : draw_index;

var<private> position : vec4f;

@vertex
fn main(@location(0) in_position : vec3f) -> @builtin(position) vec4f {
  var local : vec4f = vec4f(in_position, 1.0f);
  let index = u_draw_index.index;
  return u_view.view_projection * local;
}
)";

    const wgsl_binding* find(const std::vector<wgsl_binding>& bindings, uint32_t group, uint32_t binding)
    {
        for (const wgsl_binding& entry : bindings)
        {
            if (entry.group == group && entry.binding == binding)
            {
                return &entry;
            }
        }
        return nullptr;
    }
} // namespace

TEST_CASE("wgsl: the module-scope resource declarations are read with their group, binding and type")
{
    const std::vector<wgsl_binding> bindings = rendering_engine::gpu::reflect_wgsl(k_module);
    CHECK(bindings.size() == 11);

    const wgsl_binding* view = find(bindings, 0, 0);
    REQUIRE(view != nullptr);
    CHECK(view->kind == wgsl_resource_kind::uniform_buffer);
    REQUIRE(find(bindings, 1, 2) != nullptr);
    CHECK(find(bindings, 1, 2)->kind == wgsl_resource_kind::read_only_storage);
    REQUIRE(find(bindings, 1, 3) != nullptr);
    CHECK(find(bindings, 1, 3)->kind == wgsl_resource_kind::storage_buffer);

    const wgsl_binding* albedo = find(bindings, 2, 0);
    REQUIRE(albedo != nullptr);
    CHECK(albedo->kind == wgsl_resource_kind::texture);
    CHECK(albedo->sample_type == wgsl_sample_type::float_type);
    CHECK(albedo->dimension == rendering_engine::gpu::texture_dimension::d2);
    REQUIRE(find(bindings, 2, 64) != nullptr);
    CHECK(find(bindings, 2, 64)->kind == wgsl_resource_kind::sampler);

    const wgsl_binding* shadow = find(bindings, 2, 1);
    REQUIRE(shadow != nullptr);
    CHECK(shadow->sample_type == wgsl_sample_type::depth);
    CHECK(shadow->dimension == rendering_engine::gpu::texture_dimension::d2_array);
    REQUIRE(find(bindings, 2, 65) != nullptr);
    CHECK(find(bindings, 2, 65)->kind == wgsl_resource_kind::comparison_sampler);

    REQUIRE(find(bindings, 2, 4) != nullptr);
    CHECK(find(bindings, 2, 4)->sample_type == wgsl_sample_type::uint_type);
    REQUIRE(find(bindings, 2, 5) != nullptr);
    CHECK(find(bindings, 2, 5)->dimension == rendering_engine::gpu::texture_dimension::cube);
    REQUIRE(find(bindings, 2, 7) != nullptr);
    CHECK(find(bindings, 2, 7)->sample_type == wgsl_sample_type::sint_type);
    CHECK(find(bindings, 2, 7)->dimension == rendering_engine::gpu::texture_dimension::d3);

    const wgsl_binding* image = find(bindings, 2, 6);
    REQUIRE(image != nullptr);
    CHECK(image->kind == wgsl_resource_kind::storage_texture);
    CHECK(image->storage_format == "rgba16float");
    CHECK(image->access == rendering_engine::gpu::storage_access::write_only);

    // The comment's look-alike declaration is no binding.
    CHECK(find(bindings, 9, 9) == nullptr);
}

TEST_CASE("wgsl: push constants become a uniform buffer at the reserved binding, and the module's other text stays")
{
    std::string out;
    std::string error;
    REQUIRE(rendering_engine::gpu::bind_push_constants(k_module, 3, 200, out, error));
    CHECK(error.empty());
    CHECK(out.find("var<immediate>") == std::string::npos);
    CHECK(out.find("immediate_address_space") == std::string::npos);
    CHECK(out.find("@group(3) @binding(200) var<uniform> u_draw_index : draw_index;") != std::string::npos);
    CHECK(out.find("let index = u_draw_index.index;") != std::string::npos);
    CHECK(out.find("var local : vec4f") != std::string::npos);

    const std::vector<wgsl_binding> bindings = rendering_engine::gpu::reflect_wgsl(out);
    const wgsl_binding* push = find(bindings, 3, 200);
    REQUIRE(push != nullptr);
    CHECK(push->kind == wgsl_resource_kind::uniform_buffer);
    CHECK(bindings.size() == 12);
}

TEST_CASE("wgsl: a module without push constants is copied, and a taken reserved binding is refused")
{
    const std::string plain = "@group(0) @binding(0) var<uniform> u : vec4f;\n@fragment fn main() {}\n";
    std::string out;
    std::string error;
    REQUIRE(rendering_engine::gpu::bind_push_constants(plain, 3, 200, out, error));
    CHECK(out == plain);

    const std::string taken = "@group(3) @binding(200) var<uniform> u : vec4f;\nvar<immediate> p : u32;\n";
    CHECK_FALSE(rendering_engine::gpu::bind_push_constants(taken, 3, 200, out, error));
    CHECK_FALSE(error.empty());

    const std::string two = "var<immediate> a : u32;\nvar<immediate> b : u32;\n";
    CHECK_FALSE(rendering_engine::gpu::bind_push_constants(two, 3, 200, out, error));
}

TEST_CASE("wgsl: a directive that lists other features keeps them when the immediate feature goes")
{
    const std::string module = "enable f16, chromium_experimental_immediate;\nvar<immediate> p : u32;\n";
    std::string out;
    std::string error;
    REQUIRE(rendering_engine::gpu::bind_push_constants(module, 3, 200, out, error));
    CHECK(out.find("enable f16;") != std::string::npos);
    CHECK(out.find("chromium_experimental_immediate") == std::string::npos);
}

namespace
{
    // The instructions of a SPIR-V module, each as its words.
    std::vector<std::vector<uint32_t>> instructions_of(const std::vector<uint32_t>& spirv)
    {
        std::vector<std::vector<uint32_t>> out;
        for (size_t at = 5; at < spirv.size();)
        {
            const uint32_t count = spirv[at] >> 16;
            REQUIRE(count > 0);
            out.emplace_back(spirv.begin() + static_cast<std::ptrdiff_t>(at),
                             spirv.begin() + static_cast<std::ptrdiff_t>(at + count));
            at += count;
        }
        return out;
    }

    constexpr uint32_t op(uint32_t opcode, uint32_t words)
    {
        return (words << 16) | opcode;
    }
} // namespace

TEST_CASE("wgsl: SPIR-V 1.5 is lowered for Tint, point built-ins become private and a written-only image write-only")
{
    // A vertex stage that writes the point size, binds a uniform and writes a
    // storage image: %1 main, %2 float, %3 output pointer, %4 uniform
    // pointer, %5 the point size, %6 the uniform, %7 the image type, %8 its
    // pointer, %9 the image.
    const std::vector<uint32_t> spirv = {
        0x07230203u, 0x00010500u, 0,  20,          0, op(17, 2), 1,       // OpCapability Shader
        op(14, 3),   0,           1,                                      // OpMemoryModel Logical GLSL450
        op(15, 7),   0,           1,  0x0000006Du, 5, 6,         9,       // OpEntryPoint Vertex %1 "m" %5 %6 %9
        op(71, 4),   5,           11, 1,                                  // OpDecorate %5 BuiltIn PointSize
        op(71, 4),   6,           34, 0,                                  // OpDecorate %6 DescriptorSet 0
        op(22, 3),   2,           32,                                     // %2 = OpTypeFloat 32
        op(32, 4),   3,           3,  2,                                  // %3 = OpTypePointer Output %2
        op(59, 4),   3,           5,  3,                                  // %5 = OpVariable %3 Output
        op(32, 4),   4,           2,  2,                                  // %4 = OpTypePointer Uniform %2
        op(59, 4),   4,           6,  2,                                  // %6 = OpVariable %4 Uniform
        op(25, 9),   7,           2,  1,           0, 0,         0, 2, 2, // %7 = OpTypeImage %2 2D, storage
        op(32, 4),   8,           0,  7,                                  // %8 = OpTypePointer UniformConstant %7
        op(59, 4),   8,           9,  0,                                  // %9 = OpVariable %8 UniformConstant
        op(61, 4),   7,           13, 9,                                  // %13 = OpLoad %7 %9
        op(99, 4),   13,          14, 15,                                 // OpImageWrite %13 %14 %15
    };
    const std::vector<uint32_t> lowered = rendering_engine::gpu::spirv_for_wgsl_translation(spirv);
    REQUIRE(lowered.size() > 5);
    CHECK(lowered[1] == 0x00010300u);
    CHECK(lowered[3] == 21);

    bool point_size_decorated = false;
    bool non_readable = false;
    bool non_writable = false;
    uint32_t private_pointer = 0;
    std::vector<uint32_t> interface_ids;
    uint32_t point_size_class = 0;
    uint32_t point_size_type = 0;
    for (const std::vector<uint32_t>& instruction : instructions_of(lowered))
    {
        const uint32_t opcode = instruction[0] & 0xFFFFu;
        if (opcode == 71 && instruction[1] == 5 && instruction[2] == 11)
        {
            point_size_decorated = true;
        }
        if (opcode == 71 && instruction[1] == 9 && instruction[2] == 25)
        {
            non_readable = true;
        }
        if (opcode == 71 && instruction[1] == 9 && instruction[2] == 24)
        {
            non_writable = true;
        }
        if (opcode == 32 && instruction[2] == 6 && instruction[3] == 2)
        {
            private_pointer = instruction[1];
        }
        if (opcode == 59 && instruction[2] == 5)
        {
            point_size_type = instruction[1];
            point_size_class = instruction[3];
        }
        if (opcode == 15)
        {
            interface_ids.assign(instruction.begin() + 4, instruction.end());
        }
    }
    CHECK_FALSE(point_size_decorated);
    CHECK(non_readable);
    CHECK_FALSE(non_writable);
    CHECK(private_pointer == 20);
    CHECK(point_size_type == 20);
    CHECK(point_size_class == 6);
    // SPIR-V 1.3 lists an entry point's inputs and outputs alone: none are left.
    CHECK(interface_ids.empty());
}

TEST_CASE("wgsl: a module already at SPIR-V 1.3 with nothing to change, or one that does not parse, is kept")
{
    const std::vector<uint32_t> old = {0x07230203u, 0x00010300u, 0, 3, 0, op(17, 2), 1, op(14, 3), 0, 1};
    CHECK(rendering_engine::gpu::spirv_for_wgsl_translation(old) == old);
    const std::vector<uint32_t> broken = {0x07230203u, 0x00010500u, 0, 3, 0, op(17, 9), 1};
    CHECK(rendering_engine::gpu::spirv_for_wgsl_translation(broken) == broken);
}

TEST_CASE("wgsl: text packs into whole words with at least one NUL, and SPIR-V reads as no text")
{
    namespace gpu = rendering_engine::gpu;
    for (const std::string_view text : {std::string_view{"fn f() {}"}, std::string_view{"abcd"}, std::string_view{}})
    {
        const std::vector<uint32_t> words = gpu::wgsl_words(text);
        CHECK(words.size() == text.size() / 4 + 1);
        CHECK(gpu::wgsl_text(words) == text);
    }
    const std::vector<uint32_t> spirv{0x07230203u, 0x00010500u, 0u, 1u, 0u};
    CHECK(gpu::wgsl_text(spirv).empty());
}

TEST_CASE("wgsl: a variant's WGSL is keyed apart from its SPIR-V and DXIL")
{
    namespace gpu = rendering_engine::gpu;
    const char* path = "passes/virtual_texture_feedback.hlsl";
    const uint64_t wgsl = gpu::precompiled_shader_key(path, gpu::shader_stage::fragment, {}, gpu::shader_target::wgsl);
    CHECK(wgsl != gpu::precompiled_shader_key(path, gpu::shader_stage::fragment, {}, gpu::shader_target::spirv));
    CHECK(wgsl != gpu::precompiled_shader_key(path, gpu::shader_stage::fragment, {}, gpu::shader_target::dxil));
}

TEST_CASE("wgsl: a library shader compiles to WGSL with its push constants at the reserved binding")
{
    namespace gpu = rendering_engine::gpu;
    const char* path = "passes/virtual_texture_feedback.hlsl";
#if ALPHA_WITH_WEBGPU && !defined(__EMSCRIPTEN__)
    const std::vector<uint32_t> words =
        gpu::compile_library_shader(path, gpu::shader_stage::fragment, {}, gpu::shader_target::wgsl);
    const std::string_view text = gpu::wgsl_text(words);
    CHECK(text.find("@fragment") != std::string_view::npos);
    CHECK(text.find("@group(3) @binding(200) var<uniform>") != std::string_view::npos);
    CHECK(text.find("var<immediate>") == std::string_view::npos);
#else
    // Without the WebGPU backend, or with the browser's, the build has no Tint to translate with.
    CHECK_THROWS_AS(gpu::compile_library_shader(path, gpu::shader_stage::fragment, {}, gpu::shader_target::wgsl),
                    std::runtime_error);
#endif
}

TEST_CASE("wgsl: a module needing what WebGPU lacks is named by the feature, and a plain one by nothing")
{
    namespace gpu = rendering_engine::gpu;
    constexpr uint32_t op_capability = 17;
    const auto capability = [](uint32_t value) { return std::vector<uint32_t>{(2u << 16) | op_capability, value}; };
    const auto module = [&](std::vector<uint32_t> body)
    {
        std::vector<uint32_t> words{0x07230203u, 0x00010500u, 0u, 16u, 0u};
        const std::vector<uint32_t> shader = capability(1);
        words.insert(words.end(), shader.begin(), shader.end());
        words.insert(words.end(), body.begin(), body.end());
        return words;
    };
    CHECK(gpu::wgsl_unsupported_feature(module({})).empty());
    CHECK(gpu::wgsl_unsupported_feature(module(capability(4472))) == "ray queries");
    CHECK(gpu::wgsl_unsupported_feature(module(capability(5283))) == "mesh shaders");
    CHECK(gpu::wgsl_unsupported_feature(module(capability(5302))) == "bindless descriptor arrays");
    CHECK(gpu::wgsl_unsupported_feature(module({(5u << 16) | 60u, 1u, 2u, 3u, 4u})) == "image atomics");
    // Not SPIR-V at all, or cut short: nothing to name.
    CHECK(gpu::wgsl_unsupported_feature(std::vector<uint32_t>{1u, 2u}).empty());
    CHECK(gpu::wgsl_unsupported_feature(module({(9u << 16) | op_capability})).empty());
}

TEST_CASE("wgsl: a module needing what no shader may is refused, naming the feature, and what the device never asks "
          "for is left out")
{
    namespace gpu = rendering_engine::gpu;
    constexpr uint32_t op_capability = 17;
    const auto module = [](std::vector<uint32_t> body)
    {
        std::vector<uint32_t> words{0x07230203u, 0x00010500u, 0u, 16u, 0u, (2u << 16) | op_capability, 1u};
        words.insert(words.end(), body.begin(), body.end());
        return words;
    };
    constexpr uint32_t op_type_image = 25;
    // OpTypeImage %id %float 2D depth=0 arrayed=0 ms=0 sampled=2 format.
    const auto storage_image = [&](uint32_t format)
    { return module({(9u << 16) | op_type_image, 1u, 2u, 1u, 0u, 0u, 0u, 2u, format}); };

    SUBCASE("64-bit atomics are refused")
    {
        const std::optional<gpu::wgsl_tier_gap> gap =
            gpu::find_wgsl_tier_gap(module({(2u << 16) | op_capability, 12u}));
        REQUIRE(gap.has_value());
        CHECK(gap->feature == "64-bit atomics");
        CHECK(gap->response == gpu::wgsl_tier_response::refuse);
    }

    SUBCASE("a storage texture of a format the tier writes is not a gap")
    {
        // rgba8, rgba16f, rgba32f, r32f, r32ui and rg32f.
        for (const uint32_t format : {4u, 2u, 1u, 3u, 33u, 6u})
        {
            CHECK_FALSE(gpu::find_wgsl_tier_gap(storage_image(format)).has_value());
        }
        // Unknown names no format: the shader's declaration decides.
        CHECK_FALSE(gpu::find_wgsl_tier_gap(storage_image(0u)).has_value());
    }

    SUBCASE("a storage texture of a format outside the tier is left out, named by its format")
    {
        const std::optional<gpu::wgsl_tier_gap> gap = gpu::find_wgsl_tier_gap(storage_image(7u));
        REQUIRE(gap.has_value());
        CHECK(gap->feature == "a storage texture of format rg16f");
        CHECK(gap->response == gpu::wgsl_tier_response::leave_out);
        // rg8, r8 and r16f, which FSR 2 writes, and a format the engine has no name for.
        CHECK(gpu::find_wgsl_tier_gap(storage_image(13u))->feature == "a storage texture of format rg8");
        CHECK(gpu::find_wgsl_tier_gap(storage_image(15u))->feature == "a storage texture of format r8");
        CHECK(gpu::find_wgsl_tier_gap(storage_image(9u))->feature == "a storage texture of format r16f");
        CHECK(gpu::find_wgsl_tier_gap(storage_image(5u))->feature ==
              "a storage texture of format SPIR-V image format 5");
    }

    SUBCASE("a sampled image of any format is not a gap")
    {
        CHECK_FALSE(
            gpu::find_wgsl_tier_gap(module({(9u << 16) | op_type_image, 1u, 2u, 1u, 0u, 0u, 0u, 1u, 7u})).has_value());
    }

    SUBCASE("ray queries are left out, as the WebGPU device never asks for them")
    {
        const std::optional<gpu::wgsl_tier_gap> gap =
            gpu::find_wgsl_tier_gap(module({(2u << 16) | op_capability, 4472u}));
        REQUIRE(gap.has_value());
        CHECK(gap->feature == "ray queries");
        CHECK(gap->response == gpu::wgsl_tier_response::leave_out);
    }

    SUBCASE("a plain module has no gap, and the feature's name is what wgsl_unsupported_feature gives")
    {
        CHECK_FALSE(gpu::find_wgsl_tier_gap(module({})).has_value());
        CHECK(gpu::wgsl_unsupported_feature(module({(2u << 16) | op_capability, 12u})) == "64-bit atomics");
    }
}
