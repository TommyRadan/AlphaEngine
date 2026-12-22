// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/webgpu_limits.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using rendering_engine::gpu::clamp_to_adapter;
    using rendering_engine::gpu::webgpu_default_stage_limits;
    using rendering_engine::gpu::webgpu_desktop_stage_limits;
    using rendering_engine::gpu::webgpu_stage_limits;

    // Compiles the kernel at path to the SPIR-V its WGSL is translated from
    // and calls visit with each instruction's opcode and words.
    void for_each_kernel_instruction(const char* path,
                                     const rendering_engine::gpu::shader_defines& defines,
                                     const std::function<void(uint32_t, std::span<const uint32_t>)>& visit)
    {
        constexpr std::size_t header_words = 5;
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        const std::vector<uint32_t> spirv = rendering_engine::gpu::compile_library_shader(
            path, rendering_engine::gpu::shader_stage::compute, defines, rendering_engine::gpu::shader_target::spirv);
        std::size_t at = header_words;
        while (at < spirv.size() && (spirv[at] >> 16u) != 0)
        {
            const std::size_t count = std::min<std::size_t>(spirv[at] >> 16u, spirv.size() - at);
            visit(spirv[at] & 0xFFFFu, {spirv.data() + at, count});
            at += count;
        }
    }
} // namespace

TEST_CASE("webgpu limits: the desktop tier raises WebGPU's defaults and lowers none")
{
    // Clamped to WebGPU's defaults the tier gives the defaults, so it holds each of them.
    CHECK(clamp_to_adapter(webgpu_desktop_stage_limits, webgpu_default_stage_limits) == webgpu_default_stage_limits);
    CHECK(webgpu_desktop_stage_limits != webgpu_default_stage_limits);
    CHECK(webgpu_desktop_stage_limits.sampled_textures > webgpu_default_stage_limits.sampled_textures);
    CHECK(webgpu_desktop_stage_limits.storage_buffers > webgpu_default_stage_limits.storage_buffers);
}

TEST_CASE("webgpu limits: an adapter short of a desktop tier limit gives up that one alone")
{
    CHECK(clamp_to_adapter(webgpu_desktop_stage_limits, webgpu_desktop_stage_limits) == webgpu_desktop_stage_limits);
    webgpu_stage_limits generous = webgpu_desktop_stage_limits;
    generous.sampled_textures = 1u << 20u;
    CHECK(clamp_to_adapter(webgpu_desktop_stage_limits, generous) == webgpu_desktop_stage_limits);

    webgpu_stage_limits short_of_one = webgpu_desktop_stage_limits;
    short_of_one.storage_buffers -= 1;
    webgpu_stage_limits expected = webgpu_desktop_stage_limits;
    expected.storage_buffers = short_of_one.storage_buffers;
    CHECK(clamp_to_adapter(webgpu_desktop_stage_limits, short_of_one) == expected);
    // An adapter of WebGPU's defaults gives the defaults.
    CHECK(clamp_to_adapter(webgpu_desktop_stage_limits, webgpu_default_stage_limits) == webgpu_default_stage_limits);
}

TEST_CASE("webgpu limits: the page asks for the desktop tier the engine names, and no other limit")
{
    const std::string page = tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "cmake/web/webgpu.js");
    REQUIRE_FALSE(page.empty());
    const std::string opening = "desktopStageLimits: {";
    const std::size_t begin = page.find(opening);
    REQUIRE(begin != std::string::npos);
    const std::size_t end = page.find('}', begin);
    REQUIRE(end != std::string::npos);
    const std::string block = page.substr(begin + opening.size(), end - begin - opening.size());
    // The number the page's desktop tier gives @p name, or -1.
    const auto limit = [&block](const std::string& name) -> long
    {
        const std::size_t at = block.find(name + ": ");
        if (at == std::string::npos)
        {
            return -1;
        }
        return std::stol(block.substr(at + name.size() + 2));
    };
    CHECK(limit("maxSampledTexturesPerShaderStage") == webgpu_desktop_stage_limits.sampled_textures);
    CHECK(limit("maxSamplersPerShaderStage") == webgpu_desktop_stage_limits.samplers);
    CHECK(limit("maxStorageBuffersPerShaderStage") == webgpu_desktop_stage_limits.storage_buffers);
    CHECK(limit("maxStorageTexturesPerShaderStage") == webgpu_desktop_stage_limits.storage_textures);
    CHECK(limit("maxUniformBuffersPerShaderStage") == webgpu_desktop_stage_limits.uniform_buffers);
    // Each entry of the block is one of those five.
    std::size_t entries = 0;
    for (std::size_t at = block.find(':'); at != std::string::npos; at = block.find(':', at + 1))
    {
        ++entries;
    }
    CHECK(entries == 5);
}

TEST_CASE("webgpu limits: the distance field's kernel keeps to the threads a workgroup has by default" *
          doctest::skip(!rendering_engine::gpu::has_shader_compiler))
{
    // WebGPU's default maxComputeInvocationsPerWorkgroup, which no tier raises.
    constexpr uint32_t most_threads = 256;
    constexpr uint32_t op_execution_mode = 16;
    constexpr uint32_t mode_local_size = 17;
    uint32_t threads = 0;
    for_each_kernel_instruction("passes/global_distance_field.hlsl",
                                {},
                                [&threads](uint32_t opcode, std::span<const uint32_t> words)
                                {
                                    if (opcode == op_execution_mode && words.size() == 6 && words[2] == mode_local_size)
                                    {
                                        threads = words[3] * words[4] * words[5];
                                    }
                                });
    CHECK(threads > 0);
    CHECK(threads <= most_threads);
}

TEST_CASE("webgpu limits: the fluid's kernels write their textures in the formats they are created with" *
          doctest::skip(!rendering_engine::gpu::has_shader_compiler))
{
    // SPIR-V's ImageFormat. An unnamed one (0) becomes the 32-bit format of the texel's type in WGSL.
    constexpr uint32_t rgba16f = 2;
    constexpr uint32_t r32f = 3;
    constexpr uint32_t op_type_image = 25;
    constexpr uint32_t sampled_storage = 2;
    // Each kernel's formats, a type once.
    const std::vector<std::vector<uint32_t>> formats = {{rgba16f, r32f}, // clear: velocity, scalars and pressure
                                                        {rgba16f},       // sources: velocity and scalars
                                                        {rgba16f},       // curl
                                                        {rgba16f},       // vorticity: velocity
                                                        {rgba16f},       // advect velocity
                                                        {r32f},          // divergence
                                                        {r32f},          // jacobi: pressure
                                                        {rgba16f},       // project: velocity
                                                        {rgba16f}};      // advect scalars
    for (std::size_t kernel = 0; kernel < formats.size(); ++kernel)
    {
        CAPTURE(kernel);
        std::vector<uint32_t> written;
        for_each_kernel_instruction("passes/fluid_simulation.hlsl",
                                    {{"FLUID_KERNEL", std::to_string(kernel)}},
                                    [&written](uint32_t opcode, std::span<const uint32_t> words)
                                    {
                                        if (opcode == op_type_image && words.size() >= 9 && words[7] == sampled_storage)
                                        {
                                            written.push_back(words[8]);
                                        }
                                    });
        std::sort(written.begin(), written.end());
        CHECK(written == formats[kernel]);
    }
}

TEST_CASE("webgpu limits: the tier writes six storage formats, reads one back and offers no atomics")
{
    namespace gpu = rendering_engine::gpu;
    using gpu::texture_format;
    for (const texture_format format : {texture_format::rgba8_unorm,
                                        texture_format::rgba16_float,
                                        texture_format::rgba32_float,
                                        texture_format::r32_float,
                                        texture_format::rg32_float})
    {
        CHECK(gpu::webgpu_storage_usage(format) == gpu::texture_usage_storage);
    }
    CHECK(gpu::webgpu_storage_usage(texture_format::r32_uint) ==
          (gpu::texture_usage_storage | gpu::texture_usage_storage_read));
    CHECK(gpu::webgpu_storage_usage(texture_format::rg16_float) == 0u);
    CHECK(gpu::webgpu_storage_usage(texture_format::r8_unorm) == 0u);
}
