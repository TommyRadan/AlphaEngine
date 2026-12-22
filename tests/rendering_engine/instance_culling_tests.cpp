// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/instance_culling.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("instance culling: the parameters match the kernel's std140 block")
{
    using rendering_engine::gpu_instance_cull_params;
    CHECK(offsetof(gpu_instance_cull_params, planes) == 0);
    CHECK(offsetof(gpu_instance_cull_params, bounds_min) == 96);
    CHECK(offsetof(gpu_instance_cull_params, bounds_max) == 112);
    CHECK(offsetof(gpu_instance_cull_params, camera) == 128);
    CHECK(offsetof(gpu_instance_cull_params, counts) == 144);
    // The kernel reads and writes whole mesh_instance records.
    CHECK(sizeof(rendering_engine::mesh_instance) == 80);
}

TEST_CASE("instance culling: the kernel compiles" * doctest::skip(!rendering_engine::gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const std::vector<uint32_t> spirv = rendering_engine::gpu::compile_library_shader(
        "passes/instance_cull.hlsl", rendering_engine::gpu::shader_stage::compute);
    CHECK_FALSE(spirv.empty());
}
