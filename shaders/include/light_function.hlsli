// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the shader generated from a light function graph
// (assets/material_graph.hpp, domain "light_function") is built on. A
// generated shader includes this file, defines
//   void evaluate_light_function(light_function_input input, inout light_function_output surface)
// which writes the graph's light output over 1, and then includes
// include/light_function_stages.hlsli for its stages, which draw one layer
// of the light-function atlas (rendering_engine/lighting/light_functions.hpp)
// for one light: a fullscreen triangle over the layer, each texel the
// function at the point of the light's space the texel stands for.
//
// The layer's light comes in the light block at set 0, binding 0
// (rendering_engine::gpu_light_function_block), and the graph's own
// declarations in set 1 (include/per_material.hlsli).
#ifndef AE_LIGHT_FUNCTION_HLSLI
#define AE_LIGHT_FUNCTION_HLSLI

// The template names its declarations' set, 1, in the variant's defines.
#ifndef AE_MATERIAL_SET
#define AE_MATERIAL_SET 1
#endif
#include "include/per_material.hlsli"
#include "include/light_function_space.hlsli"

struct LightFunctionBlock
{
    // x the light's kind (LIGHT_FUNCTION_SPOT, _POINT or _DIRECTIONAL), y a
    // spot light's tan(outer angle), z the seconds since the start, w
    // unused.
    float4 light;
};

[[vk::binding(0, 0)]] ConstantBuffer<LightFunctionBlock> u_light_function;

// What the graph's nodes read: its uv node the texel's place in the
// light's space, in [0, 1], and its light_direction node the direction
// from the light in the light's frame (x forward, y tangent, z the third
// axis).
struct light_function_input
{
    float2 texCoord;
    float3 direction;
};

// What the graph writes: the light's colour is multiplied by it.
struct light_function_output
{
    float3 light;
};

// Seconds since the start: the time node.
float graph_time()
{
    return u_light_function.light.z;
}

#endif // AE_LIGHT_FUNCTION_HLSLI
