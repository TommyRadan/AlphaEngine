// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

// Volumetric fog, stage 2 of 3 (volumetric_fog_pass): the depth-aware
// upsample of the half-resolution march into a full-resolution rgba16f
// target (in-scattered light in rgb, transmittance in a). Plain bilinear
// filtering would bleed the fog of the background into the silhouette of
// a foreground object and vice versa, a bright or dark halo around every
// edge; instead each of the (up to) four half-resolution texels around
// the pixel is weighted by its bilinear weight times how closely the
// depth it was marched to matches this pixel's own, and when none of
// them matches the pixel takes the closest one outright.
//
// Texel i of the march stands for full-resolution pixel 2i (see
// volumetric_fog.frag.glsl), so an even pixel sits exactly on its texel
// and an odd one halfway between two.

[[vk::binding(0, 0)]] Texture2D marchedFog;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState marchedFog_sampler;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

// The volumetric_fog_pass params block, the same std140 layout the march
// declares (see volumetric_fog.frag.glsl); only the inverse projection
// is read here.
struct VolumetricFog
{
    float4 medium;
    float4 march;
    float4x4 inverseProjection;
};

[[vk::binding(2, 0)]] ConstantBuffer<VolumetricFog> u_fog;

// Relative view-depth difference at which a texel's weight reaches zero.
static const float DEPTH_TOLERANCE = 0.1;

// Positive view-space depth of the scene at a full-resolution pixel,
// through the unjittered inverse projection; the sampled depth is the
// pixel's NDC z. Only its z and w rows are involved, which the
// temporal-AA jitter does not touch, and it holds for perspective and
// orthographic cameras alike.
float view_depth(int2 pixel)
{
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    float4 view = mul(u_fog.inverseProjection, float4(0.0, 0.0, depth, 1.0));
    return -view.z / view.w;
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 fullSize = texture_size(sceneDepth, 0);
    int2 halfSize = texture_size(marchedFog, 0);
    int2 pixel = min(((int2)(input.texCoord * ((float2)(fullSize)))), fullSize - 1);
    float depth = view_depth(pixel);

    int2 base = pixel / 2;
    float2 f = ((float2)(pixel - base * 2)) * 0.5;

    float4 sum = ((float4)(0.0));
    float weightSum = 0.0;
    float4 closest = float4(0.0, 0.0, 0.0, 1.0);
    float closestDelta = 3.0e38;
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            float bilinear = (x == 0 ? 1.0 - f.x : f.x) * (y == 0 ? 1.0 - f.y : f.y);
            if (bilinear <= 0.0)
            {
                continue;
            }
            int2 tap = min(base + int2(x, y), halfSize - 1);
            float4 fog = marchedFog.Load(int3(tap, 0));
            float tapDepth = view_depth(min(tap * 2, fullSize - 1));
            float delta = abs(tapDepth - depth) / max(depth, 0.0001);
            float weight = bilinear * clamp(1.0 - delta / DEPTH_TOLERANCE, 0.0, 1.0);
            sum += fog * weight;
            weightSum += weight;
            if (delta < closestDelta)
            {
                closestDelta = delta;
                closest = fog;
            }
        }
    }

    return weightSum > 0.0001 ? sum / weightSum : closest;
}
