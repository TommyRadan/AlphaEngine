// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The sky: the environment cube sampled along the unprojected view ray.
// The fullscreen triangle's clip-space xy is reused as the screen
// direction lookup. Emitting it at z = w pins every fragment to the
// far plane so the depth test rejects the sky wherever scene geometry
// already wrote a nearer depth.

#include "include/bindings.hlsli"

struct varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 viewDir : VIEW_DIRECTION;
};

// Pass-private group 0: the inverse view-projection at 0, the cube map at 1.
struct Skybox
{
    float4x4 invViewProj;
};

[[vk::binding(0, 0)]] ConstantBuffer<Skybox> u_sky;
[[vk::binding(1, 0)]] TextureCube skybox;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState skybox_sampler;

varyings vs_main([[vk::location(0)]] float2 position : POSITION)
{
    // Unproject the far-plane clip point back to world space. The
    // view matrix had its translation stripped, so the eye sits at
    // the origin and the unprojected point doubles as the ray.
    float4 world = mul(u_sky.invViewProj, float4(position, 1.0, 1.0));
    varyings output;
    output.viewDir = world.xyz / world.w;
    output.position = float4(position, 1.0, 1.0);
    return output;
}

float4 ps_main(varyings input) : SV_Target0
{
    return float4(skybox.Sample(skybox_sampler, normalize(input.viewDir)).rgb, 1.0);
}
