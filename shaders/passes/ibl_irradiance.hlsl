// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Diffuse irradiance: cosine-weighted hemisphere convolution per output
// texel, written into the cube's faces as layers of a 2D array (z = face).

#include "include/ibl_common.hlsli"
#include "include/bindings.hlsli"

[[vk::binding(0, 0)]] TextureCube envMap;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState envMap_sampler;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> outIrradiance;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    uint faces;
    outIrradiance.GetDimensions(width, height, faces);
    int2 size = int2(width, height);
    int2 p = int2(dispatch_id.xy);
    int face = int(dispatch_id.z);
    if (p.x >= size.x || p.y >= size.y)
    {
        return;
    }
    float2 uv = (float2(p) + 0.5) / float2(size);
    float3 N = dir_for_face(face, uv);

    float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 right = normalize(cross(up, N));
    up = cross(N, right);

    float3 irradiance = (float3)0.0;
    float samples = 0.0;
    const float sampleDelta = 0.025;
    for (float phi = 0.0; phi < 2.0 * PI; phi += sampleDelta)
    {
        for (float theta = 0.0; theta < 0.5 * PI; theta += sampleDelta)
        {
            float3 tangent = float3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta));
            float3 dir = tangent.x * right + tangent.y * up + tangent.z * N;
            // A compute stage has no derivatives: the base level, as an
            // implicit-level lookup outside a fragment stage reads.
            irradiance += envMap.SampleLevel(envMap_sampler, dir, 0.0).rgb * cos(theta) * sin(theta);
            samples += 1.0;
        }
    }
    irradiance = PI * irradiance / max(samples, 1.0);
    outIrradiance[int3(p, face)] = float4(irradiance, 1.0);
}
