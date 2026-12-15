// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>

#include <rendering_engine/gpu/webgpu_limits.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using rendering_engine::gpu::clamp_to_adapter;
    using rendering_engine::gpu::webgpu_default_stage_limits;
    using rendering_engine::gpu::webgpu_desktop_stage_limits;
    using rendering_engine::gpu::webgpu_stage_limits;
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
