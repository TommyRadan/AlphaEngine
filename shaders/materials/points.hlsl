// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Point sprites with a per-vertex colour and an optional depth-attenuated
// size: the material colour times the per-vertex colour, with an optional
// sprite texture over the point's coordinate.

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 color : COLOR0;
    uint instance : SV_InstanceID;
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position, and with it the sprite size that decides which pixels a
    // point covers, must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float3 pointColor : COLOR0;
    // Last, so the fragment input below is a prefix of this output: on
    // Direct3D 12 the point size is an ordinary output, and a stage's
    // inputs must sit in the registers the previous stage wrote them to.
    [[vk::builtin("PointSize")]] precise float pointSize : PSIZE;
};

struct fragment_input
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 pointColor : COLOR0;
};

// A constant buffer: float4 color at 0, then float size, sizeAttenuation,
// useTexture at 16/20/24; 32 bytes.
struct Material
{
    float4 color;
    float size;
    float sizeAttenuation;
    float useTexture;
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP, 2)]] Texture2D spriteTexture;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP + BINDING_SAMPLER_OFFSET, 2)]] SamplerState spriteTexture_sampler;

vertex_output vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
    vertex_output output;
    output.pointColor = input.color;
    float4 viewPosition = mul(mul(u_frame.viewMatrix, draw.modelMatrix), float4(input.position, 1.0));
    output.position = mul(u_frame.projectionMatrix, viewPosition);

    // View space looks down -z, so -viewPosition.z is the
    // forward distance. With attenuation the size is the sprite
    // diameter at one unit of depth and shrinks with distance;
    // without it the size is a constant pixel diameter.
    float depth = max(-viewPosition.z, 0.0001);
    output.pointSize = u_material.sizeAttenuation != 0.0 ? u_material.size / depth : u_material.size;
    return output;
}

// The point coordinate, [0, 1] across the rasterized point sprite: the
// SPIR-V PointCoord built-in (decoration 11, BuiltIn; 16, PointCoord),
// which HLSL has no semantic for.
float4 ps_main(fragment_input input, [[vk::ext_decorate(11, 16)]] float2 pointCoord : POINT_COORD) : SV_Target0
{
    float4 base = u_material.color * float4(input.pointColor, 1.0);
    if (u_material.useTexture != 0.0)
    {
        // The point coordinate runs [0,1] across the rasterized point
        // sprite, so a sprite texture maps straight onto it.
        base *= spriteTexture.Sample(spriteTexture_sampler, pointCoord);
    }
    return base;
}
