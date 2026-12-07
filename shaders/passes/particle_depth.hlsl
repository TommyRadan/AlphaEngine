// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Keeps the primary view's scene depth for the next frame's particle
// collisions (rendering_engine/particles/particle_system.hpp): a coarse
// grid of it, an invocation per cell, each the depth at its cell's
// centre, in a buffer the simulation reads on the async compute queue,
// which reads no texture.

#include "include/bindings.hlsli"
#include "include/particles.hlsli"

[[vk::binding(BINDING_PARTICLE_PARAMS, 0)]] ConstantBuffer<ParticleParams> u_params;
[[vk::binding(BINDING_PARTICLE_COLLISION, 0)]] RWStructuredBuffer<float> u_collision;
[[vk::binding(BINDING_PARTICLE_SCENE_DEPTH, 0)]] Texture2D sceneDepth;
[[vk::binding(BINDING_PARTICLE_SCENE_DEPTH + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 size = u_params.counts.zw;
    if (any(dispatch_id.xy >= size))
    {
        return;
    }
    uint width;
    uint height;
    sceneDepth.GetDimensions(width, height);
    float2 uv = (float2(dispatch_id.xy) + 0.5) / float2(size);
    int2 texel = int2(min(uv * float2(width, height), float2(width, height) - 1.0));
    u_collision[dispatch_id.y * size.x + dispatch_id.x] = sceneDepth.Load(int3(texel, 0)).r;
}
