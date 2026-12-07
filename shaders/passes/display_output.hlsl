// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// The display output pass (rendering_engine::display_output_pass): in HDR
// output it encodes the composition target, where the post chain, the UI
// and the tool overlays drew gamma-2.2-encoded colour with 1 at SDR
// white, for the swapchain's display encoding. Its CPU twin is
// rendering_engine::encode_for_display (rendering_engine/display_output.hpp).
//
// u_display.encoding is the gpu::display_encoding the swapchain presents
// in: 0 SDR (the composition as the SDR swapchain stores it, a colour over
// SDR white scaled down by its brightest channel to keep its hue; linear
// for a swapchain that encodes sRGB on store), 1 HDR10
// (SMPTE ST 2084 over Rec. 2020 primaries) and 2 scRGB (linear Rec. 709,
// 1.0 at 80 nits). u_display.paperWhite is SDR white, in nits.

[[vk::binding(0, 0)]] Texture2D composition;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState composition_sampler;

// The std140 { int, float, int, int } block fills the 16-byte minimum.
struct Display
{
    int encoding;
    float paperWhite;
    int encodesSrgb;
    int pad;
};

[[vk::binding(1, 0)]] ConstantBuffer<Display> u_display;

static const float COMPOSITION_GAMMA = 2.2;
static const float SCRGB_UNIT_NITS = 80.0;
static const float PQ_PEAK_NITS = 10000.0;

// The ST 2084 inverse EOTF of @p nits.
float3 pq_encode(float3 nits)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    float3 ym1 = pow(saturate(nits / PQ_PEAK_NITS), m1);
    return pow((c1 + c2 * ym1) / (1.0 + c3 * ym1), m2);
}

// Linear Rec. 709 primaries in Rec. 2020's (ITU-R BT.2087).
float3 rec709_to_rec2020(float3 linearColor)
{
    return float3(dot(float3(0.6274040, 0.3292820, 0.0433136), linearColor),
                  dot(float3(0.0690970, 0.9195400, 0.0113612), linearColor),
                  dot(float3(0.0163916, 0.0880132, 0.8955950), linearColor));
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float3 composed = composition.Sample(composition_sampler, input.texCoord).rgb;
    if (u_display.encoding == 0)
    {
        // Scaled down by its brightest channel where that is over SDR white,
        // which keeps the hue of a highlight the tonemap took into the
        // headroom; the same as a clamp up to SDR white.
        float3 sdr = max(composed, 0.0);
        float brightest = max(sdr.r, max(sdr.g, sdr.b));
        if (brightest > 1.0)
        {
            sdr /= brightest;
        }
        return float4(u_display.encodesSrgb != 0 ? pow(sdr, COMPOSITION_GAMMA) : sdr, 1.0);
    }
    float3 linearColor = pow(max(composed, 0.0), COMPOSITION_GAMMA);
    if (u_display.encoding == 2)
    {
        return float4(linearColor * (u_display.paperWhite / SCRGB_UNIT_NITS), 1.0);
    }
    return float4(pq_encode(rec709_to_rec2020(linearColor) * u_display.paperWhite), 1.0);
}
