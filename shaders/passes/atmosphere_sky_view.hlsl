// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The atmosphere's sky-view table (atmosphere_pass): every direction of
// the sky seen from the camera's height, drawn over the shared fullscreen
// triangle into a 192 x 108 target. Each texel stands for a view zenith
// angle and an angle to the sun's horizontal direction
// (sky_view_params_from_uv), so the sun is placed in the x-z plane and the
// view direction built around it; the sky pass reads the table back
// through sky_view_uv_from_params.

#include "include/atmosphere.hlsli"
#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Pass-private group 0: the atmosphere block at 0, the transmittance table
// at 1 and the multiple-scattering table at 2.
struct sky_view_params
{
    atmosphere_params atmosphere;
};

[[vk::binding(0, 0)]] ConstantBuffer<sky_view_params> u_sky_view;
[[vk::binding(1, 0)]] Texture2D transmittance;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState transmittance_sampler;
[[vk::binding(2, 0)]] Texture2D multiple_scattering;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState multiple_scattering_sampler;


float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    atmosphere_params p = u_sky_view.atmosphere;
    float r = p.radii.z;
    float2 angles = sky_view_params_from_uv(input.texCoord, r, p.radii.x);
    float viewZenithCos = angles.x;
    float lightViewCos = angles.y;

    float muSun = p.sunDirection.z;
    float3 sunDir = float3(atmosphere_safe_sqrt(1.0 - muSun * muSun), 0.0, muSun);
    float viewZenithSin = atmosphere_safe_sqrt(1.0 - viewZenithCos * viewZenithCos);
    float3 viewDir = float3(viewZenithSin * lightViewCos,
                            viewZenithSin * atmosphere_safe_sqrt(1.0 - lightViewCos * lightViewCos),
                            viewZenithCos);
    float3 radiance = atmosphere_sky_radiance(p,
                                              transmittance,
                                              transmittance_sampler,
                                              multiple_scattering,
                                              multiple_scattering_sampler,
                                              r,
                                              viewDir,
                                              sunDir,
                                              p.sunIlluminance.xyz * p.sunIlluminance.w);
    return float4(radiance, 1.0);
}
