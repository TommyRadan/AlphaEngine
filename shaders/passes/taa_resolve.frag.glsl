// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

#include "include/bindings.glsl"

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

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 historyOut;
layout(location = 1) out vec4 sceneOut;

layout(set = 0, binding = 0) uniform texture2D currentColor_texture;
layout(set = 0, binding = 0 + BINDING_SAMPLER_OFFSET) uniform sampler currentColor_sampler;
#define currentColor sampler2D(currentColor_texture, currentColor_sampler)
layout(set = 0, binding = 1) uniform texture2D historyColor_texture;
layout(set = 0, binding = 1 + BINDING_SAMPLER_OFFSET) uniform sampler historyColor_sampler;
#define historyColor sampler2D(historyColor_texture, historyColor_sampler)
layout(set = 0, binding = 2) uniform texture2D velocity_texture;
layout(set = 0, binding = 2 + BINDING_SAMPLER_OFFSET) uniform sampler velocity_sampler;
#define velocity sampler2D(velocity_texture, velocity_sampler)
layout(set = 0, binding = 3) uniform texture2D sceneDepth_texture;
layout(set = 0, binding = 3 + BINDING_SAMPLER_OFFSET) uniform sampler sceneDepth_sampler;
#define sceneDepth sampler2D(sceneDepth_texture, sceneDepth_sampler)

layout(set = 0, binding = 4, std140) uniform Taa
{
    vec4 outputSize;
    vec4 renderSize;
    vec4 resolve;
} u_taa;

// The largest finite rgba16f value. A scene colour channel that overflowed
// to infinity (an emissive surface brighter than half floats hold) is held
// to it, and a NaN channel reads as 0, as the tonemap treats it; either
// would otherwise poison the weighted blend and, through the history, every
// frame after it. NaN is found from its bit pattern (an exponent of all ones
// with a non-zero mantissa), which no floating-point optimisation folds
// away the way it may fold isnan().
const float max_half = 65504.0;

vec3 sanitize(vec3 c)
{
    vec3 nan_mask = vec3(greaterThan(floatBitsToUint(c) & 0x7fffffffu, uvec3(0x7f800000u)));
    return mix(clamp(c, vec3(0.0), vec3(max_half)), vec3(0.0), nan_mask);
}

vec3 rgb_to_ycocg(vec3 c)
{
    return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

vec3 ycocg_to_rgb(vec3 c)
{
    return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// The history at uv through a Catmull-Rom filter: the 4x4 kernel's
// weights per axis, the inner pair folded into one bilinear tap at their
// weighted position, and the four corner taps (the smallest weights)
// dropped and the rest renormalised.
vec3 sample_history_catmull_rom(vec2 uv, vec2 size, vec2 inv)
{
    vec2 position = uv * size;
    vec2 centre = floor(position - 0.5) + 0.5;
    vec2 f = position - centre;
    vec2 f2 = f * f;
    vec2 f3 = f2 * f;
    vec2 w0 = -0.5 * f3 + f2 - 0.5 * f;
    vec2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    vec2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
    vec2 w3 = 0.5 * f3 - 0.5 * f2;
    vec2 w12 = w1 + w2;
    vec2 tc0 = (centre - 1.0) * inv;
    vec2 tc12 = (centre + w2 / w12) * inv;
    vec2 tc3 = (centre + 2.0) * inv;

    vec3 sum = texture(historyColor, vec2(tc12.x, tc0.y)).rgb * (w12.x * w0.y) +
               texture(historyColor, vec2(tc0.x, tc12.y)).rgb * (w0.x * w12.y) +
               texture(historyColor, vec2(tc12.x, tc12.y)).rgb * (w12.x * w12.y) +
               texture(historyColor, vec2(tc3.x, tc12.y)).rgb * (w3.x * w12.y) +
               texture(historyColor, vec2(tc12.x, tc3.y)).rgb * (w12.x * w3.y);
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return sanitize(sum / weight);
}

// history moved toward the box's centre until it lies inside the box.
vec3 clip_to_box(vec3 history, vec3 box_min, vec3 box_max)
{
    vec3 centre = 0.5 * (box_max + box_min);
    vec3 extent = 0.5 * (box_max - box_min) + 1e-6;
    vec3 offset = history - centre;
    vec3 ratio = abs(offset) / extent;
    float outside = max(ratio.x, max(ratio.y, ratio.z));
    return outside > 1.0 ? centre + offset / outside : history;
}

void main()
{
    vec2 output_size = u_taa.outputSize.xy;
    vec2 output_inv = u_taa.outputSize.zw;
    vec2 render_size = u_taa.renderSize.xy;
    vec2 render_inv = u_taa.renderSize.zw;
    ivec2 last = ivec2(render_size) - 1;
    // The render texel this output pixel lies in.
    ivec2 pixel = clamp(ivec2(texCoord * render_size), ivec2(0), last);

    // The neighbourhood: colour moments in YCoCg, its min/max box, and the
    // texel closest to the camera.
    vec3 current = sanitize(texelFetch(currentColor, pixel, 0).rgb);
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 box_min = vec3(1e30);
    vec3 box_max = vec3(-1e30);
    float closest_depth = texelFetch(sceneDepth, pixel, 0).r;
    ivec2 closest_pixel = pixel;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            ivec2 tap = clamp(pixel + ivec2(x, y), ivec2(0), last);
            vec3 c = rgb_to_ycocg(sanitize(texelFetch(currentColor, tap, 0).rgb));
            m1 += c;
            m2 += c * c;
            box_min = min(box_min, c);
            box_max = max(box_max, c);
            float d = texelFetch(sceneDepth, tap, 0).r;
            if (d < closest_depth)
            {
                closest_depth = d;
                closest_pixel = tap;
            }
        }
    }
    m1 /= 9.0;
    m2 /= 9.0;
    vec3 sigma = sqrt(max(m2 - m1 * m1, vec3(0.0)));
    float gamma = u_taa.resolve.w;
    vec3 clip_min = max(m1 - gamma * sigma, box_min);
    vec3 clip_max = min(m1 + gamma * sigma, box_max);

    // Reproject along the closest texel's motion. A history sample that
    // lands off-screen has nothing valid behind it.
    vec2 motion = texelFetch(velocity, closest_pixel, 0).xy;
    vec2 history_uv = texCoord - motion;
    float feedback = u_taa.resolve.z;
    if (any(lessThan(history_uv, vec2(0.0))) || any(greaterThan(history_uv, vec2(1.0))))
    {
        feedback = 0.0;
    }

    vec3 resolved = current;
    if (feedback > 0.0)
    {
        vec3 history = sample_history_catmull_rom(history_uv, output_size, output_inv);
        history = ycocg_to_rgb(clip_to_box(rgb_to_ycocg(history), clip_min, clip_max));

        // How close this frame's sample fell to the output pixel.
        float sample_weight = 1.0;
        if (render_size != output_size)
        {
            vec2 jitter_uv = 0.5 * vec2(u_taa.resolve.x, -u_taa.resolve.y);
            vec2 sample_uv = (vec2(pixel) + 0.5) * render_inv - jitter_uv;
            vec2 distance = (texCoord - sample_uv) * output_size;
            sample_weight = exp(-2.29 * dot(distance, distance));
        }

        float current_weight = (1.0 - feedback) * sample_weight / (1.0 + rgb_to_ycocg(current).x);
        float history_weight = feedback / (1.0 + rgb_to_ycocg(history).x);
        resolved = (current * current_weight + history * history_weight) / (current_weight + history_weight);
    }

    historyOut = vec4(resolved, 1.0);
    sceneOut = vec4(resolved, 1.0);
}
