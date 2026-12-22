// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Fills the view's aerial perspective volume (aerial_perspective_pass): one
// column of the frustum per thread, marched once from the camera out through
// the atmosphere, each slice keeping the light the air scattered in and what
// it lets through up to its distance. The GPU twin of
// atmosphere_model::march_aerial_perspective; the scene reads the volume back
// through include/aerial_perspective_volume.hlsli.

#include "include/aerial_perspective_volume.hlsli"
#include "include/atmosphere.hlsli"
#include "include/bindings.hlsli"

// Pass-private group 0: the parameters at 0, the transmittance table at 1,
// the multiple-scattering table at 2 and the volume at 3.
struct aerial_perspective_params
{
    atmosphere_params atmosphere;
    // rendering_engine::aerial_perspective_rays: the ray through the middle
    // of the view and what each unit of the normalised device coordinates
    // adds to it, xyz its direction, w its start's height in kilometres.
    float4 rayCenter;
    float4 rayRight;
    float4 rayUp;
    // x where the near slices end, y where the far ones do, in kilometres.
    float4 range;
};

[[vk::binding(0, 0)]] ConstantBuffer<aerial_perspective_params> u_aerial;
[[vk::binding(1, 0)]] Texture2D transmittance;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState transmittance_sampler;
[[vk::binding(2, 0)]] Texture2D multiple_scattering;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState multiple_scattering_sampler;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> volume;

[numthreads(8, 8, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    atmosphere_params p = u_aerial.atmosphere;
    float2 ndc = float2(id.xy) / (float)(AERIAL_PERSPECTIVE_SIZE - 1) * 2.0 - 1.0;
    float4 ray = u_aerial.rayCenter + u_aerial.rayRight * ndc.x + u_aerial.rayUp * ndc.y;
    float3 viewDir = normalize(ray.xyz);
    float r = clamp(p.radii.z + ray.w, p.radii.x, p.radii.y);
    float leaves = max(distance_to_sphere(r, viewDir.z, p.radii.y), 0.0);

    float3 sunDir = p.sunDirection.xyz;
    float3 sunIlluminance = p.sunIlluminance.xyz * p.sunIlluminance.w;
    float cosTheta = dot(viewDir, sunDir);
    float phaseR = rayleigh_phase(cosTheta);
    float phaseM = mie_phase(cosTheta, p.mie.w);

    float3 inScattering = float3(0.0, 0.0, 0.0);
    float3 throughput = float3(1.0, 1.0, 1.0);
    volume[uint3(id.xy, 0)] = float4(inScattering, 1.0);
    volume[uint3(id.xy, AERIAL_PERSPECTIVE_SLICES)] = float4(throughput, 1.0);
    float before = 0.0;
    for (uint slice = 1; slice < AERIAL_PERSPECTIVE_SLICES; ++slice)
    {
        float after = min(aerial_perspective_slice_distance(slice, u_aerial.range.xy), leaves);
        float dt = (after - before) / (float)AERIAL_PERSPECTIVE_SLICE_STEPS;
        for (uint step = 0; step < AERIAL_PERSPECTIVE_SLICE_STEPS; ++step)
        {
            atmosphere_march_air(p,
                                 transmittance,
                                 transmittance_sampler,
                                 multiple_scattering,
                                 multiple_scattering_sampler,
                                 r,
                                 viewDir,
                                 sunDir,
                                 sunIlluminance,
                                 phaseR,
                                 phaseM,
                                 before + ((float)step + 0.5) * dt,
                                 dt,
                                 inScattering,
                                 throughput);
        }
        volume[uint3(id.xy, slice)] = float4(inScattering, 1.0);
        volume[uint3(id.xy, AERIAL_PERSPECTIVE_SLICES + slice)] = float4(throughput, 1.0);
        before = after;
    }
}
