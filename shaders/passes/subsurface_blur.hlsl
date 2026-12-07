// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"

// The screen-space subsurface diffusion, stages 1 and 2 of 3
// (subsurface_scattering_pass), after Jimenez et al. ("Separable
// Subsurface Scattering", 2015): the diffuse light of the pixels whose
// material has a scattering profile blurred along one screen direction a
// stage, each channel by a Gaussian as wide on the surface as the
// profile's radius times the channel's share of it, the taps that leave
// the surface (another profile, or a depth off it by more than the
// radius) taking the centre's own light instead.
//
// The scattering materials write their light on a checkerboard
// (include/subsurface.hlsli): the pixels whose x + y is even hold the
// diffuse, the others the rest of the light, and every one the profile's
// number, negated, in its alpha. The first stage reads that image and
// writes the horizontal blur of the diffuse with the profile's number in
// alpha (0 where there is none); the second blurs that vertically and
// adds the rest of the light, from the checkerboard's other pixels, with
// 1 in alpha where a profile was, which the composite copies back.

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState source_sampler;
[[vk::binding(1, 0)]] Texture2D sceneColor;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;
[[vk::binding(2, 0)]] Texture2D sceneDepth;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneDepth_sampler;

// std140, rendering_engine::subsurface_blur_params.
struct SubsurfaceBlur
{
    // xy the step between taps' directions in pixels (1, 0) or (0, 1), z 1
    // for the first stage, w the taps.
    float4 direction;
    // x the pixels a world unit spans at a view depth of 1.
    float4 lens;
    float4x4 inverseProjection;
};

[[vk::binding(3, 0)]] ConstantBuffer<SubsurfaceBlur> u_blur;

// The profiles by number (rendering_engine::subsurface_profiles): the
// colour in xyz, the radius in w.
struct SubsurfaceProfiles
{
    float4 profiles[256];
};

[[vk::binding(4, 0)]] ConstantBuffer<SubsurfaceProfiles> u_profiles;

// The most taps a direction (subsurface_diffusion_taps).
static const int SSS_MAX_TAPS = 21;

// The widest blur a channel spreads over, in pixels either side.
static const float SSS_MAX_PIXELS = 64.0;

float view_depth(int2 pixel)
{
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    float4 view = mul(u_blur.inverseProjection, float4(0.0, 0.0, depth, 1.0));
    return -view.z / view.w;
}

bool diffuse_pixel(int2 pixel)
{
    return ((pixel.x + pixel.y) & 1) == 0;
}

// The profile's number at pixel, 0 for none.
float profile_at(int2 pixel)
{
    if (u_blur.direction.z > 0.5)
    {
        float alpha = sceneColor.Load(int3(pixel, 0)).a;
        return alpha < -0.5 ? round(-alpha) : 0.0;
    }
    return round(source.Load(int3(pixel, 0)).a);
}

// The mean of the four neighbours of pixel that hold the same profile on
// the checkerboard's other colour, or fallback where none does.
float3 neighbours_mean(int2 pixel, int2 size, float profile, float3 fallback)
{
    float3 sum = ((float3)(0.0));
    float count = 0.0;
    int2 offsets[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    for (int i = 0; i < 4; ++i)
    {
        int2 neighbour = pixel + offsets[i];
        if (any(neighbour < int2(0, 0)) || any(neighbour >= size))
        {
            continue;
        }
        float4 value = sceneColor.Load(int3(neighbour, 0));
        if (value.a < -0.5 && abs(round(-value.a) - profile) < 0.5)
        {
            sum += value.rgb;
            count += 1.0;
        }
    }
    return count > 0.0 ? sum / count : fallback;
}

// The diffuse light at pixel: in the first stage its own where the
// checkerboard keeps the diffuse there, else its neighbours'; in the
// second the first stage's blur.
float3 diffuse_at(int2 pixel, int2 size, float profile)
{
    if (u_blur.direction.z > 0.5)
    {
        if (diffuse_pixel(pixel))
        {
            return sceneColor.Load(int3(pixel, 0)).rgb;
        }
        return neighbours_mean(pixel, size, profile, ((float3)(0.0)));
    }
    return source.Load(int3(pixel, 0)).rgb;
}

// The light other than the diffuse at pixel, from the checkerboard: its
// own where it holds it, else its neighbours'.
float3 rest_at(int2 pixel, int2 size, float profile)
{
    if (!diffuse_pixel(pixel))
    {
        return sceneColor.Load(int3(pixel, 0)).rgb;
    }
    return neighbours_mean(pixel, size, profile, ((float3)(0.0)));
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    int2 size = texture_size(sceneColor, 0);
    int2 pixel = min(((int2)(input.position.xy)), size - 1);
    float profile = profile_at(pixel);
    if (profile < 0.5)
    {
        return ((float4)(0.0));
    }

    float4 entry = u_profiles.profiles[min(int(profile), 255)];
    float3 color = entry.xyz;
    float radius = entry.w;
    float depth = max(view_depth(pixel), 1e-4);
    // Each channel's standard deviation in pixels: the distance it
    // scatters on the surface, projected at the pixel's depth.
    float3 sigma = min(color * radius * u_blur.lens.x / depth, ((float3)(SSS_MAX_PIXELS / 3.0)));
    float widest = max(sigma.x, max(sigma.y, sigma.z));
    float3 centre = diffuse_at(pixel, size, profile);

    float3 blurred = centre;
    if (widest >= 0.5)
    {
        int taps = clamp(int(u_blur.direction.w), 1, SSS_MAX_TAPS);
        float3 safeSigma = max(sigma, ((float3)(1e-3)));
        float3 sum = ((float3)(0.0));
        float3 weights = ((float3)(0.0));
        for (int i = 0; i < taps; ++i)
        {
            // Taps over three of the widest channel's deviations either
            // side, the middle one on the pixel itself.
            float t = taps > 1 ? (2.0 * float(i) / float(taps - 1) - 1.0) * 3.0 * widest : 0.0;
            int2 tap = clamp(pixel + int2(round(u_blur.direction.xy * t)), int2(0, 0), size - 1);
            float3 weight = exp(-0.5 * (t * t) / (safeSigma * safeSigma));
            float3 value = centre;
            if (abs(profile_at(tap) - profile) < 0.5)
            {
                // Follow the surface: a tap off it in depth by more than
                // the radius falls back to the centre's light.
                float off = (view_depth(tap) - depth) / max(radius, 1e-4);
                value = lerp(centre, diffuse_at(tap, size, profile), saturate(1.0 - off * off));
            }
            sum += weight * value;
            weights += weight;
        }
        blurred = sum / max(weights, ((float3)(1e-6)));
    }

    if (u_blur.direction.z > 0.5)
    {
        return float4(blurred, profile);
    }
    return float4(blurred + rest_at(pixel, size, profile), 1.0);
}
