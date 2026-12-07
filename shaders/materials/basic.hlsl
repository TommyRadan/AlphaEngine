// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Unlit textured surface: position + uv through the camera and the
// per-draw model matrix, and a colour tint, optionally multiplied by the
// albedo map. The ORDER_INDEPENDENT variant writes the order-independent
// transparency targets in place of the scene colour
// (include/order_independent.hlsli).

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/order_independent.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    uint instance : SV_InstanceID;
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
};

// A constant buffer: float4 color at 0, float useTexture at 16; 32 bytes.
struct Material
{
    float4 color;
    float useTexture;
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP, 2)]] Texture2D albedoTexture;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP + BINDING_SAMPLER_OFFSET, 2)]] SamplerState albedoTexture_sampler;

vertex_output vs_main(vertex_input input)
{
    DrawData draw = draw_record(input.instance);
    vertex_output output;
    output.texCoord = input.uv;
    float4x4 MVP = mul(u_frame.viewProjectionMatrix, draw.modelMatrix);
    output.position = mul(MVP, float4(input.position, 1.0));
    return output;
}

ae_fragment_output ps_main(vertex_output input) AE_FRAGMENT_TARGET
{
    float4 base = u_material.color;
    if (u_material.useTexture != 0.0)
    {
        base *= albedoTexture.Sample(albedoTexture_sampler, input.texCoord);
    }
    return ae_fragment_result(base, input.position);
}
