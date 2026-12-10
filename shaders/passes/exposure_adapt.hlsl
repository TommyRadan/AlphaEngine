// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// Auto exposure (auto_exposure_pass), stage 3: eye adaptation, drawn into
// a 1 x 1 target. The last reduction level is 4 x 4, so four bilinear taps
// at the quarter points average it (and so the whole frame); the ratio of
// its channels is the log2 geometric-mean luminance of the metered pixels
// (see exposure_luminance.hlsl). That becomes a target brightness in
// EV100 (log2(L * S / K) with the usual S = 100, K = 12.5, i.e.
// log2 L + 3), clamped to the configured [min, max] range, and the adapted
// brightness eases toward it from last frame's value with an exponential
// approach at the rate for its direction: speed.x while the scene
// brightens, speed.y while it darkens. A reset (the first metered frame,
// or the first after re-enabling) snaps to the target instead, so nothing
// fades in from a stale or undefined value. A frame with nothing metered
// (every pixel black) keeps last frame's value, or on a reset starts from
// the brightness at which the exposure is exactly 1.
//
// The output texel carries r = the adapted EV100 (next frame's history,
// copied out by the store stage) and g = log2 of the exposure tonemap
// applies: the scale that maps the adapted average luminance to middle
// grey (0.18), raised by the compensation in stops. Both are logs, so the
// rgba16f target keeps them precise over the whole EV range.

[[vk::binding(0, 0)]] Texture2D luminance;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState luminance_sampler;
[[vk::binding(1, 0)]] Texture2D history;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState history_sampler;

// std140, 32 bytes, mirroring auto_exposure_pass's params block:
//     0   float4 range  x min EV100, y max EV100, z compensation in stops,
//                     w 1 to snap to the target (reset), else 0
//    16   float4 speed  x rate while brightening, y rate while darkening
//                     (per second), z this frame's delta in seconds
struct Adaptation
{
    float4 range;
    float4 speed;
};

[[vk::binding(2, 0)]] ConstantBuffer<Adaptation> u_adapt;

static const float MIDDLE_GREY = 0.18;

// EV100 of an average luminance L is log2(L) + 3; this is the brightness
// whose middle-grey exposure is exactly 1.
static const float NEUTRAL_EV = 3.0 + log2(MIDDLE_GREY);

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 metered = 0.25 * (luminance.SampleLevel(luminance_sampler, float2(0.25, 0.25), 0.0).rg +
                           luminance.SampleLevel(luminance_sampler, float2(0.75, 0.25), 0.0).rg +
                           luminance.SampleLevel(luminance_sampler, float2(0.25, 0.75), 0.0).rg +
                           luminance.SampleLevel(luminance_sampler, float2(0.75, 0.75), 0.0).rg);

    float previous = history.Load(int3(int2(0, 0), 0)).r;
    // NaN or infinity, from the bit pattern (an exponent of all ones):
    // WGSL, which the WebGPU backend translates this to, has neither
    // isnan() nor isinf().
    bool reset = u_adapt.range.w > 0.5 || (asuint(previous) & 0x7fffffffu) >= 0x7f800000u;

    float target;
    if (metered.g > 1.0e-6)
    {
        target = clamp(metered.r / metered.g + 3.0, u_adapt.range.x, u_adapt.range.y);
    }
    else
    {
        target = reset ? clamp(NEUTRAL_EV, u_adapt.range.x, u_adapt.range.y) : previous;
    }

    float adapted = target;
    if (!reset)
    {
        float rate = target > previous ? u_adapt.speed.x : u_adapt.speed.y;
        adapted = previous + (target - previous) * (1.0 - exp(-u_adapt.speed.z * rate));
    }

    // The average luminance of the adapted brightness is 2^(adapted - 3).
    float logExposure = log2(MIDDLE_GREY) - (adapted - 3.0) + u_adapt.range.z;
    return float4(adapted, logExposure, 0.0, 1.0);
}
