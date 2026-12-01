// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The "rim_scroll" material of the custom_material_demo, a shader asset of
// the game's content rather than of the engine: a base colour, times a
// pattern texture whose coordinates scroll with time while the SCROLL
// keyword is set, plus a Fresnel-style rim that brightens the silhouette.
// It reads the view and the draw through the engine's headers, as the
// built-in materials do, and the parameters, the texture slot and the
// keywords the game module declares through include/per_material.hlsli.
//
//   parameters  base_color (float4), rim_color (float4), rim_power (float),
//               scroll_speed (float2, texture repeats per second)
//   texture     pattern (2D), which sets USE_PATTERN while bound
//   keywords    USE_PATTERN, SCROLL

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
    [[vk::location(2)]] float2 tex_coord : TEXCOORD0;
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
    output.tex_coord = input.uv;
    output.position = mul(u_frame.viewProjectionMatrix, world);
    return output;
}

float4 ps_main(varyings input) : SV_Target0
{
    ae_material_fragment(input);
    float3 n = normalize(input.world_normal);
    float3 v = normalize(u_frame.cameraPosition.xyz - input.world_position);

    float3 albedo = material_param(base_color).rgb;
#ifdef USE_PATTERN
    float2 uv = input.tex_coord;
#ifdef SCROLL
    uv += material_param(scroll_speed) * u_frame.time.x;
#endif
    albedo *= material_texture_2d(pattern).Sample(material_sampler(pattern), uv).rgb;
#endif

    float facing = clamp(dot(n, v), 0.0, 1.0);
    float rim = pow(1.0 - facing, max(material_param(rim_power), 0.01));
    float3 color = albedo * (0.35 + 0.65 * facing) + material_param(rim_color).rgb * rim;
    return float4(color, 1.0);
}
