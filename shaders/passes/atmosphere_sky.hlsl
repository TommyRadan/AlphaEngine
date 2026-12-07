// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The atmosphere's sky (skybox_pass while an atmosphere is drawn): the
// fullscreen triangle at the far plane, as passes/skybox.hlsl draws the
// environment's cube, each fragment reading the view's sky-view table along
// its world-space view ray and adding the sun disk, the sun's light through
// the transmittance toward it, where the ray meets the disk above the
// ground.

#include "include/atmosphere.hlsli"
#include "include/bindings.hlsli"

struct varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 viewDir : VIEW_DIRECTION;
};

// Pass-private group 0: the sky block (the atmosphere and the inverse
// view-projection) at 0, the transmittance table at 1, the sky-view table
// at 2.
struct atmosphere_sky_params
{
    atmosphere_params atmosphere;
    float4x4 invViewProj;
};

[[vk::binding(0, 0)]] ConstantBuffer<atmosphere_sky_params> u_sky;
[[vk::binding(1, 0)]] Texture2D transmittance;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState transmittance_sampler;
[[vk::binding(2, 0)]] Texture2D sky_view;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sky_view_sampler;


varyings vs_main([[vk::location(0)]] float2 position : POSITION)
{
    // The view matrix had its translation stripped, so the unprojected
    // far-plane point is the view ray.
    float4 world = mul(u_sky.invViewProj, float4(position, 1.0, 1.0));
    varyings output;
    output.viewDir = world.xyz / world.w;
    output.position = float4(position, 1.0, 1.0);
    return output;
}

float4 ps_main(varyings input) : SV_Target0
{
    atmosphere_params p = u_sky.atmosphere;
    float3 viewDir = normalize(input.viewDir);
    float3 sunDir = p.sunDirection.xyz;
    float r = p.radii.z;
    float bottom = p.radii.x;

    bool ground = ray_meets_ground(r, viewDir.z, bottom);
    float2 uv = sky_view_uv_from_params(ground, viewDir.z, atmosphere_light_view_cos(viewDir, sunDir), r, bottom);
    float3 radiance = sky_view.SampleLevel(sky_view_sampler, uv, 0.0).rgb;

    // The disk: the sun's illuminance over its solid angle, through the
    // air toward it, darkened toward its limb and scaled to the share the
    // settings draw; its edge eased over a tenth of its radius.
    float angularRadius = p.radii.w;
    float cosAngle = dot(viewDir, sunDir);
    if (!ground && p.sunIlluminance.w > 0.0 && cosAngle > cos(angularRadius * 1.1))
    {
        float angle = acos(clamp(cosAngle, -1.0, 1.0));
        float x = saturate(angle / angularRadius);
        float limb = 1.0 - 0.6 * (1.0 - sqrt(saturate(1.0 - x * x)));
        float edge = 1.0 - smoothstep(0.9, 1.1, angle / angularRadius);
        float solidAngle = PI * angularRadius * angularRadius;
        float3 disk = p.sunIlluminance.xyz / solidAngle * atmosphere_transmittance(p, transmittance, transmittance_sampler, r, viewDir.z);
        radiance += disk * (limb * edge * p.sunDirection.w);
    }
    return float4(radiance, 1.0);
}
