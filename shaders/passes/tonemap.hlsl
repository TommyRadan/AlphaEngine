// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

// A selectable tonemap curve followed by an explicit gamma-2.2 encode.
// The LDR target and the swapchain are plain UNORM images (no sRGB
// format, so no encode on store), so the framebuffer is treated as linear
// and the encode has to happen here. Gamma 2.2 is visually indistinguishable
// from the piecewise sRGB curve at these magnitudes and is the standard
// chain partner for these operators. On a surface that offers only an sRGB
// swapchain format, which encodes on store, u_tonemap.encodeGamma is 0 and
// the output stays linear, so gamma is applied once.
//
// In HDR output the view draws into the composition target, a float
// image where 1 is SDR white, and u_tonemap.headroom (above 1) is how far
// over it the display reaches. The curve's result is kept while its
// brightest channel stays at or below hdrTonemapKnee and, above it,
// scaled along a hue-preserving shoulder that reaches the headroom where
// the curve reaches 1 (rendering_engine::hdr_tonemap is the CPU twin). A
// headroom of 1 skips it, so the SDR image is unchanged.
//
// u_tonemap.op selects the curve and matches the
// rendering_engine::tonemap_operator enumerator values exactly:
// 0 = none (clamp only), 1 = Reinhard, 2 = ACES filmic.
//
// tonemap_pass builds eight variants from three keywords, so an effect
// that is off costs nothing:
//   USE_AUTO_EXPOSURE  the exposure comes from auto_exposure_pass's 1x1
//                      result (g = log2 exposure) instead of
//                      u_tonemap.exposure.
//   USE_COLOR_GRADING  the display-referred colour, after the gamma
//                      encode, goes through the strip lookup table and is
//                      blended with the ungraded colour by
//                      u_tonemap.gradingIntensity.
//   USE_FILM_EFFECTS   the film effects of the view's camera (see
//                      rendering_engine/passes/post/film_effects.hpp):
//                      the HDR image is sampled through the chromatic
//                      aberration, sharpened and vignetted before the
//                      exposure, and the grain is added to the displayed
//                      colour after the grading. Each effect whose strength
//                      is 0 is skipped by a branch on the block, the same
//                      for every pixel.

[[vk::binding(0, 0)]] Texture2D sceneColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;

// The std140 block: exposure at offset 0, op at 4, gradingIntensity at 8,
// encodeGamma at 12 and headroom at 16, padded to 32 bytes. The film
// variant reads rendering_engine::film_effects_block after it, from offset
// 32, field for field, every field four bytes.
struct Tonemap
{
    float exposure;
    int op;
    float gradingIntensity;
    int encodeGamma;
    float headroom;
#ifdef USE_FILM_EFFECTS
    // Three scalars, not a float3, which std140 aligns to 16 bytes: the
    // film block starts at offset 32 under the Vulkan and the Direct3D
    // layouts alike.
    float padding0;
    float padding1;
    float padding2;
    float aberration;
    int aberrationSamples;
    float vignette;
    float vignetteScaleX;
    float vignetteScaleY;
    float vignetteStart;
    float vignetteInverseWidth;
    float grain;
    float grainInverseSize;
    float grainResponse;
    uint grainSeed;
    float sharpen;
    float sharpenRadius;
#else
    float3 padding;
#endif
};

// rendering_engine::hdr_tonemap_knee.
static const float hdrTonemapKnee = 0.6;

[[vk::binding(1, 0)]] ConstantBuffer<Tonemap> u_tonemap;

#ifdef USE_COLOR_GRADING
// The N^2 x N strip LUT (see rendering_engine::color_grading_settings):
// N slices of N x N texels side by side, red across a slice, green down
// it (row 0, the image's top row, is green 0) and blue slice by slice.
[[vk::binding(2, 0)]] Texture2D gradingLut;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState gradingLut_sampler;

// Trilinear lookup of @p color (display-referred, [0, 1]) in the strip:
// the hardware filters red and green bilinearly inside a slice, with the
// coordinates kept on the outer texel centres so no tap bleeds into the
// neighbouring slice, and the two slices around blue are blended here.
float3 apply_grading_lut(float3 color)
{
    float size = float(texture_size(gradingLut, 0).y);
    float3 scaled = clamp(color, 0.0, 1.0) * (size - 1.0);
    float slice = floor(scaled.b);
    float nextSlice = min(slice + 1.0, size - 1.0);
    float2 inSlice = float2((scaled.r + 0.5) / (size * size), (scaled.g + 0.5) / size);
    float3 lower = gradingLut.SampleLevel(gradingLut_sampler, inSlice + float2(slice / size, 0.0), 0.0).rgb;
    float3 upper = gradingLut.SampleLevel(gradingLut_sampler, inSlice + float2(nextSlice / size, 0.0), 0.0).rgb;
    return lerp(lower, upper, scaled.b - slice);
}
#endif

#ifdef USE_AUTO_EXPOSURE
// auto_exposure_pass's adaptation result: r = adapted EV100, g = log2 of
// the exposure to apply.
[[vk::binding(3, 0)]] Texture2D adaptedExposure;
[[vk::binding(3 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState adaptedExposure_sampler;
#endif

#ifdef USE_FILM_EFFECTS
// Rec. 709 luminance weights.
static const float3 film_luma = float3(0.2126, 0.7152, 0.0722);

// The HDR image at uv, held half a texel inside its edges so that a tap
// past them repeats the edge, whatever the image's sampler wraps to.
float3 scene_at(float2 uv, float2 texel)
{
    return sceneColor.SampleLevel(sceneColor_sampler, clamp(uv, 0.5 * texel, 1.0 - 0.5 * texel), 0.0).rgb;
}

// How much of red, green and blue a sample t of the way along the
// aberration carries: red at 0, green at 0.5, blue at 1, blending
// linearly between them.
float3 aberration_spectrum(float t)
{
    return float3(saturate(1.0 - 2.0 * t), 1.0 - abs(2.0 * t - 1.0), saturate(2.0 * t - 1.0));
}

// The HDR image at uv through the lateral chromatic aberration: samples
// along the line from the centre through uv, red the nearest the centre
// and blue the farthest, each channel the weighted mean of its samples.
float3 aberrated_scene(float2 uv, float2 texel)
{
    float2 fromCentre = uv - 0.5;
    int samples = u_tonemap.aberrationSamples;
    float3 sum = 0.0;
    float3 weight = 0.0;
    for (int i = 0; i < samples; ++i)
    {
        float t = float(i) / float(samples - 1);
        float3 spectrum = aberration_spectrum(t);
        float2 at = 0.5 + fromCentre * (1.0 + u_tonemap.aberration * (2.0 * t - 1.0));
        sum += scene_at(at, texel) * spectrum;
        weight += spectrum;
    }
    return sum / weight;
}

// A pixel's exposed luminance compressed to [0, 1), so the sharpening
// weighs a highlight's difference about as the display shows it.
float sharpen_luma(float3 color, float exposure)
{
    float luma = max(dot(color, film_luma) * exposure, 0.0);
    return luma / (1.0 + luma);
}

// The factor that sharpens the pixel at uv, whose unaberrated colour is
// centre: its compressed luminance moves away from the mean of its four
// neighbours' by u_tonemap.sharpen times its difference from it, held to
// the range they span, so no edge overshoots and rings. Only the
// luminance moves, so the sharpening adds no colour fringes.
float sharpen_factor(float2 uv, float2 texel, float3 centre, float exposure)
{
    float2 reach = texel * u_tonemap.sharpenRadius;
    float middle = sharpen_luma(centre, exposure);
    float up = sharpen_luma(scene_at(uv - float2(0.0, reach.y), texel), exposure);
    float down = sharpen_luma(scene_at(uv + float2(0.0, reach.y), texel), exposure);
    float left = sharpen_luma(scene_at(uv - float2(reach.x, 0.0), texel), exposure);
    float right = sharpen_luma(scene_at(uv + float2(reach.x, 0.0), texel), exposure);
    float lowest = min(middle, min(min(up, down), min(left, right)));
    float highest = max(middle, max(max(up, down), max(left, right)));
    float mean = 0.25 * (up + down + left + right);
    float target = clamp(middle + u_tonemap.sharpen * (middle - mean), lowest, highest);
    // Back to linear luminance: both lie below 1 since highest does.
    float linearMiddle = middle / (1.0 - middle);
    float linearTarget = target / (1.0 - target);
    return linearMiddle > 1.0e-6 ? linearTarget / linearMiddle : 1.0;
}

// How much the vignette leaves of the pixel at uv: 1 inside
// u_tonemap.vignetteStart, easing down to 1 - u_tonemap.vignette at the
// corners, which lie at distance 1.
float vignette_factor(float2 uv)
{
    float radius = length((uv - 0.5) * float2(u_tonemap.vignetteScaleX, u_tonemap.vignetteScaleY));
    float t = saturate((radius - u_tonemap.vignetteStart) * u_tonemap.vignetteInverseWidth);
    return 1.0 - u_tonemap.vignette * t * t * (3.0 - 2.0 * t);
}

// An integer hash (PCG's output permutation over an LCG step).
uint grain_hash(uint value)
{
    uint state = value * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// A value in [0, 1) for the grain cell, different every frame.
float grain_cell(int2 cell)
{
    uint hash = grain_hash(uint(cell.x) + grain_hash(uint(cell.y) + grain_hash(u_tonemap.grainSeed)));
    return float(hash >> 8u) * (1.0 / 16777216.0);
}

// Value noise in [-0.5, 0.5] over cells of the grain's size, at the output
// pixel position pixel.
float grain_noise(float2 pixel)
{
    float2 at = pixel * u_tonemap.grainInverseSize;
    float2 base = floor(at);
    float2 blend = at - base;
    blend = blend * blend * (3.0 - 2.0 * blend);
    int2 cell = int2(base);
    float top = lerp(grain_cell(cell), grain_cell(cell + int2(1, 0)), blend.x);
    float bottom = lerp(grain_cell(cell + int2(0, 1)), grain_cell(cell + int2(1, 1)), blend.x);
    return lerp(top, bottom, blend.y) - 0.5;
}

// The displayed colour with the grain added, weighted toward the
// mid-tones by u_tonemap.grainResponse.
float3 add_grain(float3 display, float2 pixel)
{
    float luma = saturate(dot(display, film_luma));
    float weight = lerp(1.0, 4.0 * luma * (1.0 - luma), u_tonemap.grainResponse);
    return saturate(display + grain_noise(pixel) * u_tonemap.grain * weight);
}
#endif

// Krzysztof Narkowicz's ACES filmic approximation.
float3 aces_filmic(float3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

// Reinhard's x / (1 + x) shoulder.
float3 reinhard(float3 x)
{
    return x / (1.0 + x);
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
#ifdef USE_AUTO_EXPOSURE
    float exposure = exp2(adaptedExposure.Load(int3(int2(0, 0), 0)).g);
#else
    float exposure = u_tonemap.exposure;
#endif
#ifdef USE_FILM_EFFECTS
    float2 texel = 1.0 / float2(texture_size(sceneColor, 0));
    float3 scene = u_tonemap.aberration > 0.0 ? aberrated_scene(input.texCoord, texel)
                                              : scene_at(input.texCoord, texel);
    if (u_tonemap.sharpen > 0.0)
    {
        float3 centre = u_tonemap.aberration > 0.0 ? scene_at(input.texCoord, texel) : scene;
        scene *= sharpen_factor(input.texCoord, texel, centre, exposure);
    }
    if (u_tonemap.vignette > 0.0)
    {
        scene *= vignette_factor(input.texCoord);
    }
    float3 hdr = scene * exposure;
#else
    float3 hdr = sceneColor.Sample(sceneColor_sampler, input.texCoord).rgb * exposure;
#endif
    float3 mapped;
    if (u_tonemap.op == 2)
    {
        mapped = aces_filmic(hdr);
    }
    else if (u_tonemap.op == 1)
    {
        mapped = reinhard(hdr);
    }
    else
    {
        mapped = hdr;
    }
    float3 ldr = clamp(mapped, 0.0, 1.0);
    float3 srgb = pow(ldr, ((float3)(1.0 / 2.2)));
#ifdef USE_COLOR_GRADING
    srgb = lerp(srgb, apply_grading_lut(srgb), u_tonemap.gradingIntensity);
#endif
#ifdef USE_FILM_EFFECTS
    if (u_tonemap.grain > 0.0)
    {
        srgb = add_grain(srgb, input.position.xy);
    }
#endif
    // The grading table is display-referred, so the encode happens either
    // way and is undone for an sRGB swapchain.
    if (u_tonemap.headroom <= 1.0)
    {
        return float4(u_tonemap.encodeGamma != 0 ? srgb : pow(srgb, ((float3)(2.2))), 1.0);
    }
    float3 linearColor = pow(srgb, ((float3)(2.2)));
    float brightest = max(ldr.r, max(ldr.g, ldr.b));
    if (brightest > hdrTonemapKnee)
    {
        float past = (brightest - hdrTonemapKnee) / (1.0 - hdrTonemapKnee);
        linearColor *= 1.0 + (u_tonemap.headroom - 1.0) * past * past / brightest;
    }
    return float4(u_tonemap.encodeGamma != 0 ? pow(linearColor, ((float3)(1.0 / 2.2))) : linearColor, 1.0);
}
