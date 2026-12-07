// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The alpha-tested caster pipeline the directional and local-light shadow
// passes share. The vertex stage is shadow.hlsl's transform, plus the
// texture coordinate the fragment stage samples the caster's albedo alpha
// at; the caster's model matrix comes from its record in the draw-data
// buffer (group 1), the one the scene pass reads for it. The fragment
// stage discards where an ALPHA_TEST standard material's surface alpha
// falls below its cutoff, so the shadow map holds the same cut-out the
// scene pass draws. The depth itself comes from the rasteriser; there is
// no colour attachment.
//
// A transparent standard material's translucent shadow
// (include/translucent_shadow.hlsli) is cast through the same stages:
// compiled with AE_SHADOW_DITHER the fragment stage discards where the
// surface alpha does not exceed the texel's dither threshold, and compiled
// with AE_SHADOW_COLOR it writes the light the surface lets through, by its
// base colour and alpha, and its depth into the transmittance map's colour
// attachment.
//
// Group 2 is the caster's own standard-material group, bound as it is for
// the scene pass (group 1 is the draw-data group); only the parameter
// block and the albedo map are read. The albedo map is sampled
// unconditionally: an unbound slot holds the device's opaque white
// placeholder, which leaves the alpha unchanged.

#include "include/bindings.hlsli"
#include "include/per_draw.hlsli"
#include "include/shadow_light.hlsli"
#include "include/translucent_shadow.hlsli"

struct vertex_output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
};

// The leading rows of standard.hlsl's Material block
// (standard_material::material_ubo_size).
struct Material
{
    float4 baseColor;
    float4 emissive;
    float4 params;    // z opacity
    float4 iblParams; // z alpha cutoff
};

[[vk::binding(BINDING_MATERIAL_PARAMS, 2)]] ConstantBuffer<Material> u_material;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP, 2)]] Texture2D albedoMap;
[[vk::binding(BINDING_MATERIAL_ALBEDO_MAP + BINDING_SAMPLER_OFFSET, 2)]] SamplerState albedoMap_sampler;

vertex_output vs_main([[vk::location(0)]] float3 position : POSITION,
                      [[vk::location(1)]] float2 uv : TEXCOORD0,
                      uint instance : SV_InstanceID)
{
    DrawData draw = draw_record(instance);
    vertex_output output;
    output.texCoord = uv;
    output.position = mul(mul(u_light.lightViewProj, draw.modelMatrix), float4(position, 1.0));
    return output;
}

#ifdef AE_SHADOW_COLOR

float4 ps_main(vertex_output input) : SV_Target0
{
    float4 albedo = albedoMap.Sample(albedoMap_sampler, input.texCoord);
    float alpha = u_material.baseColor.a * u_material.params.z * albedo.a;
    return translucent_shadow_texel(u_material.baseColor.rgb * albedo.rgb, alpha, input.position);
}

#else

void ps_main(vertex_output input)
{
    float alpha = u_material.baseColor.a * u_material.params.z *
                  albedoMap.Sample(albedoMap_sampler, input.texCoord).a;
#ifdef AE_SHADOW_DITHER
    if (alpha <= translucent_shadow_dither_threshold(input.position.xy))
#else
    if (alpha < u_material.iblParams.z)
#endif
    {
        discard;
    }
}

#endif
