// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

// The lens flare's ghosts and halo (see
// rendering_engine/passes/post/lens_flare.hpp), drawn from a blurred level
// of bloom_pass's pyramid of the image's highlights into a target the pass
// then adds over the HDR image by the camera's lens_settings::lens_flare.
// Each pixel gathers, mirrored through the image's centre, the highlights
// along the line through the centre that a lens reflects onto it.

[[vk::binding(0, 0)]] Texture2D highlights;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState highlights_sampler;

// rendering_engine::lens_flare_block, field for field.
struct LensFlare
{
    float threshold;
    int ghostCount;
    float ghostSpacing;
    float haloRadius;
    float haloStrength;
    float dispersion;
    float aspect;
};

[[vk::binding(1, 0)]] ConstantBuffer<LensFlare> u_flare;

// The highlights at uv past the flare's threshold, keeping their hue.
float3 flare_source(float2 uv)
{
    float3 color = highlights.SampleLevel(highlights_sampler, uv, 0.0).rgb;
    float brightness = max(color.r, max(color.g, color.b));
    return color * (max(brightness - u_flare.threshold, 0.0) / max(brightness, 1.0e-4));
}

// flare_source split into its colours along offset: red one way, blue the
// other.
float3 dispersed(float2 uv, float2 offset)
{
    return float3(flare_source(uv + offset).r, flare_source(uv).g, flare_source(uv - offset).b);
}

// How far uv lies from the image's centre, 1 at the corners.
float from_centre(float2 uv)
{
    float2 square = float2(u_flare.aspect, 1.0);
    return length((uv - 0.5) * square) / length(0.5 * square);
}

// Fades a sample out toward the image's edges, so a ghost leaves no seam
// where its line runs out of the image.
float edge_fade(float2 uv)
{
    float2 inside = saturate(min(uv, 1.0 - uv) * 8.0);
    return inside.x * inside.y;
}

// The tint of the ghosts at distance t from the centre (1 at the corners):
// red near the centre through green to blue at the corners, half mixed
// with white, as a lens's coatings tint its reflections.
float3 ghost_tint(float t)
{
    float s = saturate(t);
    float3 spectrum = float3(saturate(1.0 - 2.0 * s), 1.0 - abs(2.0 * s - 1.0), saturate(2.0 * s - 1.0));
    return lerp(float3(1.0, 1.0, 1.0), spectrum, 0.5);
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    float2 square = float2(u_flare.aspect, 1.0);
    float2 mirrored = 1.0 - input.texCoord;
    float2 toCentre = 0.5 - mirrored;
    // The unit direction toward the centre in image heights, and the
    // dispersion's and the halo's offsets along it back in uv.
    float2 towards = toCentre * square;
    float reach = length(towards);
    towards = reach > 1.0e-5 ? towards / reach : float2(0.0, 0.0);
    float2 dispersion = towards * u_flare.dispersion / square;

    float3 ghosts = 0.0;
    float2 step = toCentre * u_flare.ghostSpacing;
    for (int i = 0; i < u_flare.ghostCount; ++i)
    {
        float2 at = mirrored + step * float(i);
        float weight = pow(saturate(1.0 - from_centre(at)), 10.0) * edge_fade(at);
        ghosts += dispersed(at, dispersion) * weight;
    }
    ghosts *= ghost_tint(from_centre(input.texCoord));

    float2 haloAt = mirrored + towards * u_flare.haloRadius / square;
    float haloWeight = u_flare.haloStrength * pow(saturate(1.0 - from_centre(haloAt)), 5.0) * edge_fade(haloAt);
    float3 halo = dispersed(haloAt, dispersion) * haloWeight;

    return float4(ghosts + halo, 1.0);
}
