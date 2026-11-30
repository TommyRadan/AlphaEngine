// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/bindless.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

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

TEST_CASE("bindless shaders: the GLSL tables name the group the device builds")
{
    CHECK(gpu::shader_bindings::bindless_set == gpu::bindless_group);
    CHECK(gpu::shader_bindings::bindless_textures == gpu::bindless_texture_binding);
    CHECK(gpu::shader_bindings::bindless_samplers == gpu::bindless_sampler_binding);

    // A fragment shader that samples a texture of the table through a
    // sampler of the table, both picked by push constant.
    constexpr const char* source = R"(#version 450
#include "include/bindless.glsl"

layout(push_constant) uniform Indices
{
    uint texture_index;
    uint sampler_index;
} u_indices;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

void main()
{
    color = bindless_sample_2d(u_indices.texture_index, u_indices.sampler_index, uv)
          + texture(samplerCube(bindless_textures_cube[nonuniformEXT(u_indices.texture_index)],
                                bindless_samplers[u_indices.sampler_index]), vec3(uv, 1.0));
}
)";
    gpu::shader_compile_options options{};
    options.name = "bindless_tests";
    const std::vector<uint32_t> spirv = gpu::compile_glsl_to_spirv(source, gpu::shader_stage::fragment, options);
    CHECK_FALSE(spirv.empty());
}
