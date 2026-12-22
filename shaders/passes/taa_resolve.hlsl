// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_utils.hlsli"
#include "include/fullscreen.hlsli"

// The temporal resolve, on the HDR scene colour ahead of motion blur, bloom
// and tonemap. The current jittered frame is blended with the accumulated
// history; because the projection jitter moves the sub-pixel sample every
// frame, the blend converges to a supersampled image. Per pixel:
//
// 1. Closest-depth velocity dilation: of the 3x3 neighbourhood, the texel
//    nearest the camera gives the motion vector, so the edge of a moving
//    object carries its motion a texel out and its silhouette does not
//    reproject with the background behind it.
// 2. The history is fetched at texCoord - motion through a Catmull-Rom
//    filter (five bilinear taps standing in for the 4x4 kernel, the corner
//    taps dropped), which stays sharp where a bilinear fetch would soften a
//    little more every frame the history is reprojected.
// 3. Variance clipping in YCoCg: the history is clipped toward the
//    neighbourhood's mean into the box mean ± gamma standard deviations
//    spans (intersected with the neighbourhood's min/max box), so history
//    no longer matching the present frame is pulled back without the
//    blocky look of a min/max clamp. History that reprojects off-screen is
//    dropped.
// 4. Current and history are blended with weights divided by one plus their
//    luma, so a lone HDR highlight cannot dominate the history and flicker.
//
// Below render scale 1 the current frame is at the render resolution and
// the history and the output at the output resolution: each output pixel
// reads the render texel it lies in (and that texel's neighbourhood), and
// the current sample counts by how close the point it saw (the texel's
// centre moved back by the jitter) lies to the output pixel's centre, a
// Gaussian of about a pixel, so the accumulation fills in what one frame's
// samples miss. At render scale 1 every output pixel has its own sample
// every frame, which counts fully.
//
// The resolve writes two targets: the next frame's history (location 0)
// and this frame's scene colour (location 1), which bloom then composites
// into, so the history keeps the resolve alone.
// rendering_engine/passes/post/taa_resolve_math.hpp is the same maths in
// C++, and passes/post/temporal_upscaler.hpp the sample weighting; the
// unit tests check both.
//
// u_taa: outputSize = (width, height, 1/width, 1/height) of the output,
// renderSize the same of the render resolution, resolve.xy = this frame's
// jitter in NDC, resolve.z = the history feedback weight, 0 while the
// history is unusable (the first frame, a resize, a camera change or cut,
// a no-camera frame), resolve.w = the variance box's gamma.

struct resolve_output
{
    float4 historyOut : SV_Target0;
    float4 sceneOut : SV_Target1;
};

[[vk::binding(0, 0)]] Texture2D currentColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState currentColor_sampler;
[[vk::binding(1, 0)]] Texture2D historyColor;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState historyColor_sampler;
[[vk::binding(2, 0)]] Texture2D velocity;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState velocity_sampler;
[[vk::binding(3, 0)]] Texture2D sceneDepth;
[[vk::binding(3 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

struct Taa
{
    float4 outputSize;
    float4 renderSize;
    float4 resolve;
};

[[vk::binding(4, 0)]] ConstantBuffer<Taa> u_taa;

// The largest finite rgba16f value. A scene colour channel that overflowed
// to infinity (an emissive surface brighter than half floats hold) is held
// to it, and a NaN channel reads as 0, as the tonemap treats it; either
// would otherwise poison the weighted blend and, through the history, every
// frame after it. NaN is found from its bit pattern (an exponent of all ones
// with a non-zero mantissa), which no floating-point optimisation folds
// away the way it may fold isnan().
static const float max_half = 65504.0;

// The relative step between neighbouring half floats.
static const float half_float_step = 1.0 / 1024.0;

float3 sanitize(float3 c)
{
    float3 nan_mask = (float3)((asuint(c) & 0x7fffffffu) > 0x7f800000u);
    return lerp(clamp(c, ((float3)(0.0)), ((float3)(max_half))), ((float3)(0.0)), nan_mask);
}

float3 rgb_to_ycocg(float3 c)
{
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 ycocg_to_rgb(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// The history at uv through a Catmull-Rom filter: the 4x4 kernel's
// weights per axis, the inner pair folded into one bilinear tap at their
// weighted position, and the four corner taps (the smallest weights)
// dropped and the rest renormalised.
float3 sample_history_catmull_rom(float2 uv, float2 size, float2 inv)
{
    float2 position = uv * size;
    float2 centre = floor(position - 0.5) + 0.5;
    float2 f = position - centre;
    float2 f2 = f * f;
    float2 f3 = f2 * f;
    float2 w0 = -0.5 * f3 + f2 - 0.5 * f;
    float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    float2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
    float2 w3 = 0.5 * f3 - 0.5 * f2;
    float2 w12 = w1 + w2;
    float2 tc0 = (centre - 1.0) * inv;
    float2 tc12 = (centre + w2 / w12) * inv;
    float2 tc3 = (centre + 2.0) * inv;

    float3 sum = historyColor.Sample(historyColor_sampler, float2(tc12.x, tc0.y)).rgb * (w12.x * w0.y) +
               historyColor.Sample(historyColor_sampler, float2(tc0.x, tc12.y)).rgb * (w0.x * w12.y) +
               historyColor.Sample(historyColor_sampler, float2(tc12.x, tc12.y)).rgb * (w12.x * w12.y) +
               historyColor.Sample(historyColor_sampler, float2(tc3.x, tc12.y)).rgb * (w3.x * w12.y) +
               historyColor.Sample(historyColor_sampler, float2(tc12.x, tc3.y)).rgb * (w12.x * w3.y);
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return sanitize(sum / weight);
}

// history moved toward the box's centre until it lies inside the box. The
// chroma keeps the slack the history's rounding to rgba16f takes, a step of
// the box's luma: around a grey surface the box is flat along both chroma
// axes, and that rounding, over an extent of nearly nothing, would decide
// how far the luma is clipped.
float3 clip_to_box(float3 history, float3 box_min, float3 box_max)
{
    float3 centre = 0.5 * (box_max + box_min);
    float chroma_slack = max(box_max.x * half_float_step, 1e-6);
    float3 extent = 0.5 * (box_max - box_min) + float3(1e-6, chroma_slack, chroma_slack);
    float3 offset = history - centre;
    float3 ratio = abs(offset) / extent;
    float outside = max(ratio.x, max(ratio.y, ratio.z));
    return outside > 1.0 ? centre + offset / outside : history;
}

resolve_output ps_main(fullscreen_varyings input)
{
    float2 output_size = u_taa.outputSize.xy;
    float2 output_inv = u_taa.outputSize.zw;
    float2 render_size = u_taa.renderSize.xy;
    float2 render_inv = u_taa.renderSize.zw;
    int2 last = ((int2)(render_size)) - 1;
    // The render texel this output pixel lies in.
    int2 pixel = clamp(((int2)(input.texCoord * render_size)), ((int2)(0)), last);

    // The neighbourhood: colour moments in YCoCg, its min/max box, and the
    // texel closest to the camera.
    float3 current = sanitize(currentColor.Load(int3(pixel, 0)).rgb);
    float3 m1 = ((float3)(0.0));
    float3 m2 = ((float3)(0.0));
    float3 box_min = ((float3)(1e30));
    float3 box_max = ((float3)(-1e30));
    float closest_depth = sceneDepth.Load(int3(pixel, 0)).r;
    int2 closest_pixel = pixel;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int2 tap = clamp(pixel + int2(x, y), ((int2)(0)), last);
            float3 c = rgb_to_ycocg(sanitize(currentColor.Load(int3(tap, 0)).rgb));
            m1 += c;
            m2 += c * c;
            box_min = min(box_min, c);
            box_max = max(box_max, c);
            float d = sceneDepth.Load(int3(tap, 0)).r;
            if (depth_is_nearer(d, closest_depth, 0.0))
            {
                closest_depth = d;
                closest_pixel = tap;
            }
        }
    }
    m1 /= 9.0;
    m2 /= 9.0;
    float3 sigma = sqrt(max(m2 - m1 * m1, ((float3)(0.0))));
    float gamma = u_taa.resolve.w;
    float3 clip_min = max(m1 - gamma * sigma, box_min);
    float3 clip_max = min(m1 + gamma * sigma, box_max);

    // Reproject along the closest texel's motion. A history sample that
    // lands off-screen has nothing valid behind it.
    float2 motion = velocity.Load(int3(closest_pixel, 0)).xy;
    float2 history_uv = input.texCoord - motion;
    float feedback = u_taa.resolve.z;
    if (any(history_uv < 0.0) || any(history_uv > 1.0))
    {
        feedback = 0.0;
    }

    float3 resolved = current;
    if (feedback > 0.0)
    {
        float3 history = sample_history_catmull_rom(history_uv, output_size, output_inv);
        history = ycocg_to_rgb(clip_to_box(rgb_to_ycocg(history), clip_min, clip_max));

        // How close this frame's sample fell to the output pixel.
        float sample_weight = 1.0;
        if (any(render_size != output_size))
        {
            float2 jitter_uv = 0.5 * float2(u_taa.resolve.x, -u_taa.resolve.y);
            float2 sample_uv = (((float2)(pixel)) + 0.5) * render_inv - jitter_uv;
            float2 offset = (input.texCoord - sample_uv) * output_size;
            sample_weight = exp(-2.29 * dot(offset, offset));
        }

        float current_weight = (1.0 - feedback) * sample_weight / (1.0 + rgb_to_ycocg(current).x);
        float history_weight = feedback / (1.0 + rgb_to_ycocg(history).x);
        resolved = (current * current_weight + history * history_weight) / (current_weight + history_weight);
    }

    resolve_output output;
    output.historyOut = float4(resolved, 1.0);
    output.sceneOut = float4(resolved, 1.0);
    return output;
}
