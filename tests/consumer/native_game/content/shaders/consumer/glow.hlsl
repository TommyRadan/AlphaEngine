// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The "consumer_glow" material of the native consumer game, a shader in
// the game's content rather than the engine's: a flat colour that
// brightens towards the silhouette. A Release build of the game runs on
// the variants of it the game's variants.json lists, which alpha_shaderc
// compiles into the game's table at build time.
//
//   parameters  color (float4)

#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/per_material.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
    uint instance : SV_InstanceID;
};

struct varyings
{
    // The depth pre-pass runs this stage in a depth-only pipeline, so the
    // clip position must come out identical in both.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float3 world_position : WORLD_POSITION;
    [[vk::location(1)]] float3 world_normal : WORLD_NORMAL;
    AE_MATERIAL_SLOT_VARYING
};

varyings vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
    varyings output;
    ae_material_vertex(draw, output);
    float4 world = mul(draw.modelMatrix, float4(input.position, 1.0));
    output.world_position = world.xyz;
    output.world_normal = mul((float3x3)draw.normalMatrix, input.normal);
    output.position = mul(u_frame.viewProjectionMatrix, world);
    return output;
}

float4 ps_main(varyings input) : SV_Target0
{
    ae_material_fragment(input);
    float3 n = normalize(input.world_normal);
    float3 v = normalize(u_frame.cameraPosition.xyz - input.world_position);
    float rim = 1.0 - clamp(dot(n, v), 0.0, 1.0);
    float3 color = material_param(color).rgb;
    return float4(color * (0.4 + 0.6 * rim * rim), 1.0);
}
