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
// tonemap_pass builds four variants from two keywords, so an effect that
// is off costs nothing:
//   USE_AUTO_EXPOSURE  the exposure comes from auto_exposure_pass's 1x1
//                      result (g = log2 exposure) instead of
//                      u_tonemap.exposure.
//   USE_COLOR_GRADING  the display-referred colour, after the gamma
//                      encode, goes through the strip lookup table and is
//                      blended with the ungraded colour by
//                      u_tonemap.gradingIntensity.

[[vk::binding(0, 0)]] Texture2D sceneColor;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;

// The std140 block: exposure at offset 0, op at 4, gradingIntensity at 8,
// encodeGamma at 12 and headroom at 16, padded to 32 bytes.
struct Tonemap
{
    float exposure;
    int op;
    float gradingIntensity;
    int encodeGamma;
    float headroom;
    float3 padding;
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
    float3 hdr = sceneColor.Sample(sceneColor_sampler, input.texCoord).rgb * exposure;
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
