// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include <rendering_engine/gpu/bindless.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <tests/support/test_support.hpp>

namespace gpu = rendering_engine::gpu;

TEST_CASE("bindless slots: slots go out lowest first until the table is full")
{
    gpu::bindless_slot_allocator slots{3};
    CHECK(slots.allocate() == 0);
    CHECK(slots.allocate() == 1);
    CHECK(slots.allocate() == 2);
    CHECK(slots.allocate() == gpu::invalid_bindless_index);
    CHECK(slots.live() == 3);
    CHECK(slots.high_water() == 3);
}

TEST_CASE("bindless slots: a released slot is reused, the lowest first")
{
    gpu::bindless_slot_allocator slots{8};
    for (int i = 0; i < 6; ++i)
    {
        slots.allocate();
    }
    slots.release(4);
    slots.release(1);
    slots.release(3);
    CHECK(slots.live() == 3);
    CHECK(slots.allocate() == 1);
    CHECK(slots.allocate() == 3);
    CHECK(slots.allocate() == 4);
    CHECK(slots.allocate() == 6);
    CHECK(slots.high_water() == 7);
}

TEST_CASE("bindless slots: releasing a slot that is not allocated changes nothing")
{
    gpu::bindless_slot_allocator slots{4};
    const gpu::bindless_index first = slots.allocate();
    slots.release(first);
    slots.release(first);
    slots.release(3);
    slots.release(gpu::invalid_bindless_index);
    CHECK(slots.live() == 0);
    CHECK(slots.allocate() == first);
    CHECK(slots.allocate() == 1);
}

TEST_CASE("bindless slots: steady churn keeps the table as small as the peak")
{
    gpu::bindless_slot_allocator slots{1024};
    std::vector<gpu::bindless_index> live;
    for (int frame = 0; frame < 200; ++frame)
    {
        // Every frame streams 10 textures in and, once 50 are resident,
        // the 10 oldest out.
        for (int i = 0; i < 10; ++i)
        {
            live.push_back(slots.allocate());
        }
        if (live.size() > 50)
        {
            for (int i = 0; i < 10; ++i)
            {
                slots.release(live.front());
                live.erase(live.begin());
            }
        }
    }
    CHECK(slots.live() == 50);
    CHECK(slots.high_water() == 60);
}

TEST_CASE("bindless shaders: the tables name the group the device builds" * doctest::skip(!gpu::has_shader_compiler))
{
    CHECK(gpu::shader_bindings::bindless_set == gpu::bindless_group);
    CHECK(gpu::shader_bindings::bindless_textures == gpu::bindless_texture_binding);
    CHECK(gpu::shader_bindings::bindless_samplers == gpu::bindless_sampler_binding);

    // A pixel shader that samples a texture of the table through a
    // sampler of the table, both picked by push constant.
    constexpr const char* source = R"(#include "include/bindless.hlsli"

struct picked_indices
{
    uint texture_index;
    uint sampler_index;
};
[[vk::push_constant]] ConstantBuffer<picked_indices> u_indices;

float4 ps_main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    return bindless_sample_2d(u_indices.texture_index, u_indices.sampler_index, uv)
         + bindless_textures_cube[NonUniformResourceIndex(u_indices.texture_index)].Sample(
               bindless_samplers[u_indices.sampler_index], float3(uv, 1.0));
}
)";
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    gpu::shader_compile_options options{};
    options.name = "bindless_tests";
    const std::vector<uint32_t> spirv = gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, options);
    CHECK_FALSE(spirv.empty());
}
