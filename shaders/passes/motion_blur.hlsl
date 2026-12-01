// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Camera motion blur (motion_blur_pass), drawn over the shared fullscreen
// triangle into a full-resolution rgba16f target the rest of the HDR post
// chain (bloom, auto exposure, tonemap) then reads instead of the scene
// colour. Each pixel averages the scene colour along its own motion vector
// from velocity_pass: the UV displacement since the previous frame,
// unjittered, so a static camera blurs nothing whatever the temporal-AA
// jitter. The vector is scaled by the shutter (the fraction of one frame's
// motion the exposure spans), measured in pixels, clamped to the maximum
// radius and sampled symmetrically about the pixel, so the smear stays
// centred on where the surface is this frame. The taps start at a per-pixel
// interleaved-gradient-noise offset (moved per frame while temporal AA is
// there to average it), turning a low tap count's banding into fine noise.
// A pixel whose motion is under half a pixel keeps its colour unblurred.

[[vk::binding(0, 0)]] Texture2D sceneColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;
[[vk::binding(1, 0)]] Texture2D velocity;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState velocity_sampler;

// std140, 32 bytes, mirroring motion_blur_pass's params block:
//     0   float4 blur   x shutter scale, y max radius in pixels, z tap count,
//                     w noise frame offset
//    16   float4 frame  xy target size in pixels, zw 1 / size
struct MotionBlur
{
    float4 blur;
    float4 frame;
};

[[vk::binding(2, 0)]] ConstantBuffer<MotionBlur> u_blur;

// Upper bound of the tap count; the pass clamps its setting to this too.
static const int MAX_TAPS = 32;

float interleaved_gradient_noise(float2 pixel, float frame)
{
    pixel += 5.588238 * frame;
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float4 center = sceneColor.Sample(sceneColor_sampler, input.texCoord);

    // This frame's motion in pixels, scaled by the shutter and clamped to
    // the maximum radius without changing its direction.
    float2 motion = velocity.Sample(velocity_sampler, input.texCoord).xy * u_blur.frame.xy * u_blur.blur.x;
    float motionLength = length(motion);
    if (motionLength < 0.5)
    {
        return center;
    }
    motion *= min(motionLength, u_blur.blur.y) / motionLength;
    float2 motionUv = motion * u_blur.frame.zw;

    int taps = clamp(int(u_blur.blur.z), 2, MAX_TAPS);
    float offset = interleaved_gradient_noise(input.position.xy, u_blur.blur.w);
    float3 sum = ((float3)(0.0));
    for (int i = 0; i < taps; ++i)
    {
        // Spread the taps over [-0.5, 0.5] of the vector, centred on the
        // pixel, each shifted by the same sub-tap offset.
        float t = (float(i) + offset) / float(taps) - 0.5;
        sum += sceneColor.Sample(sceneColor_sampler, input.texCoord + motionUv * t).rgb;
    }
    return float4(sum / float(taps), center.a);
}
