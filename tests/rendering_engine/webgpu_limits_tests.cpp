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
    using rendering_engine::gpu::resolve_webgpu_tier;
    using rendering_engine::gpu::webgpu_default_stage_limits;
    using rendering_engine::gpu::webgpu_desktop_stage_limits;
    using rendering_engine::gpu::webgpu_stage_limits;
    using rendering_engine::gpu::webgpu_tier;
} // namespace

TEST_CASE("webgpu limits: the desktop tier raises WebGPU's defaults and lowers none")
{
    CHECK(webgpu_desktop_stage_limits.covers(webgpu_default_stage_limits));
    CHECK_FALSE(webgpu_default_stage_limits.covers(webgpu_desktop_stage_limits));
    CHECK(webgpu_desktop_stage_limits.sampled_textures > webgpu_default_stage_limits.sampled_textures);
    CHECK(webgpu_desktop_stage_limits.storage_buffers > webgpu_default_stage_limits.storage_buffers);
}

TEST_CASE("webgpu limits: an adapter without one of the desktop tier's limits falls to the core tier")
{
    CHECK(resolve_webgpu_tier(webgpu_tier::desktop, webgpu_desktop_stage_limits) == webgpu_tier::desktop);
    webgpu_stage_limits generous = webgpu_desktop_stage_limits;
    generous.sampled_textures = 1u << 20u;
    CHECK(resolve_webgpu_tier(webgpu_tier::desktop, generous) == webgpu_tier::desktop);

    webgpu_stage_limits short_of_one = webgpu_desktop_stage_limits;
    short_of_one.storage_buffers -= 1;
    CHECK(resolve_webgpu_tier(webgpu_tier::desktop, short_of_one) == webgpu_tier::core);
    CHECK(resolve_webgpu_tier(webgpu_tier::desktop, webgpu_default_stage_limits) == webgpu_tier::core);

    // The other tiers are what they ask for on any adapter.
    CHECK(resolve_webgpu_tier(webgpu_tier::adapter, webgpu_default_stage_limits) == webgpu_tier::adapter);
    CHECK(resolve_webgpu_tier(webgpu_tier::core, webgpu_desktop_stage_limits) == webgpu_tier::core);
}

TEST_CASE("webgpu limits: the page asks for the desktop tier the engine names")
{
    const std::string page = tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "cmake/web/webgpu.js");
    REQUIRE_FALSE(page.empty());
    const std::size_t block = page.find("desktopStageLimits: {");
    REQUIRE(block != std::string::npos);
    // The number the page's desktop tier gives @p name, or -1.
    const auto limit = [&page, block](const std::string& name) -> long
    {
        const std::size_t at = page.find(name + ": ", block);
        if (at == std::string::npos)
        {
            return -1;
        }
        return std::stol(page.substr(at + name.size() + 2));
    };
    CHECK(limit("maxSampledTexturesPerShaderStage") == webgpu_desktop_stage_limits.sampled_textures);
    CHECK(limit("maxSamplersPerShaderStage") == webgpu_desktop_stage_limits.samplers);
    CHECK(limit("maxStorageBuffersPerShaderStage") == webgpu_desktop_stage_limits.storage_buffers);
    CHECK(limit("maxStorageTexturesPerShaderStage") == webgpu_desktop_stage_limits.storage_textures);
    CHECK(limit("maxUniformBuffersPerShaderStage") == webgpu_desktop_stage_limits.uniform_buffers);
}
