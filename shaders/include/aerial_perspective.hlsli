// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The aerial perspective of the scene's surfaces: the air of the view's
// atmosphere between the camera and the fragment dims its light and adds the
// sunlight it scatters, read from the volume the scene pass binds in its
// per-frame group (set 0). While the view has none, the per-frame block says
// so and every colour stays as it is.
//
// The media in front of a surface apply from the surface toward the camera:
// this air first, then the scene's fog (include/fog.hlsli), then the
// volumetric fog, which its own pass composites over the finished colour.
// rendering_engine/lighting/atmosphere.hpp says why none counts twice.
//
// Built with NO_FOG, a material that takes no fog takes none of this either.
// The reduced lit path (AE_REDUCED_LIT, include/lit_shading.hlsli) has no
// texture to spare for the volume and estimates the air instead.
#ifndef AE_AERIAL_PERSPECTIVE_HLSLI
#define AE_AERIAL_PERSPECTIVE_HLSLI

#include "include/aerial_perspective_volume.hlsli"
#include "include/bindings.hlsli"
#include "include/fog.hlsli"
#include "include/per_frame.hlsli"
#include "include/screen_space_reflections.hlsli"

#ifdef AE_REDUCED_LIT
#include "include/atmosphere_phase.hlsli"

// rendering_engine::aerial_perspective_estimate_reach.
static const float AERIAL_PERSPECTIVE_ESTIMATE_REACH = 300.0;

// The mean of exp(-t) over t from 0 to x, for x of zero or more.
float3 aerial_mean_exponential(float3 x)
{
    return select(x < 1e-3, 1.0 - 0.5 * x, (1.0 - exp(-x)) / max(x, 1e-3));
}

// The mean densities, as shares of the ground's, of the Rayleigh (x) and the
// Mie (y) air between two heights in kilometres.
float2 aerial_mean_density(float from, float to, float2 inverseScaleHeights)
{
    float2 a = max(from, 0.0) * inverseScaleHeights;
    float2 b = max(to, 0.0) * inverseScaleHeights;
    return exp(-min(a, b)) * aerial_mean_exponential(float3(abs(b - a), 0.0)).xy;
}

// The air over a distance in kilometres along viewDir from a height above the
// ground: the GPU twin of rendering_engine::estimate_aerial_perspective.
aerial_perspective_sample estimate_aerial_perspective(AerialPerspectiveEstimate estimate,
                                                      float height,
                                                      float3 viewDir,
                                                      float kilometres)
{
    float reach = clamp(kilometres, 0.0, AERIAL_PERSPECTIVE_ESTIMATE_REACH);
    float curve = reach * reach * (1.0 - viewDir.z * viewDir.z) / (3.0 * estimate.sunLight.w);
    float2 lengths = reach * aerial_mean_density(
        height, height + viewDir.z * reach + curve, float2(estimate.rayleigh.w, estimate.mie.z));

    float3 rayleigh = estimate.rayleigh.xyz * lengths.x;
    float mie = estimate.mie.x * lengths.y;
    float3 depth = rayleigh + estimate.mie.y * lengths.y;
    float cosTheta = dot(viewDir, estimate.sun.xyz);
    float3 scattered = estimate.sunLight.rgb *
                           (rayleigh * rayleigh_phase(cosTheta) + mie * mie_phase(cosTheta, estimate.mie.w)) +
                       estimate.multipleScattering.rgb * (rayleigh + mie);

    aerial_perspective_sample air;
    air.inScattering = scattered * aerial_mean_exponential(depth);
    air.transmittance = exp(-depth);
    return air;
}
#else
// Read through the reflection history's sampler, which is linear and clamped.
[[vk::binding(BINDING_AERIAL_PERSPECTIVE, 0)]] Texture3D aerial_perspective_volume;
#endif

// The air between the camera and worldPosition, a point in the view.
aerial_perspective_sample aerial_perspective_at(float3 worldPosition)
{
    aerial_perspective_sample air;
    air.inScattering = float3(0.0, 0.0, 0.0);
    air.transmittance = float3(1.0, 1.0, 1.0);
#ifndef NO_FOG
    float4 params = u_frame.aerialPerspective;
    if (params.x > 0.0)
    {
        // An orthographic view's rays run side by side from its plane.
        float metres = params.z > 0.5 ? -mul(u_frame.viewMatrix, float4(worldPosition, 1.0)).z
                                      : distance(u_frame.cameraPosition.xyz, worldPosition);
#ifdef AE_REDUCED_LIT
        float3 fromCamera = worldPosition - u_frame.cameraPosition.xyz;
        float3 viewDir = params.z > 0.5 ? -u_frame.viewMatrix[2].xyz : fromCamera / max(metres, 1e-4);
        float height = u_frame.aerialEstimate.sun.w + (fromCamera.z - viewDir.z * metres) * 0.001;
        air = estimate_aerial_perspective(u_frame.aerialEstimate, height, viewDir, metres * 0.001);
#else
        float4 clip = mul(u_frame.viewProjectionMatrix, float4(worldPosition, 1.0));
        air = sample_aerial_perspective(aerial_perspective_volume,
                                        screen_space_reflection_history_sampler,
                                        clip.xy / max(clip.w, 1e-6),
                                        metres * 0.001,
                                        params.xy);
#endif
    }
#endif
    return air;
}

// The colour of a surface at worldPosition seen through the air.
float3 apply_aerial_perspective(float3 color, float3 worldPosition)
{
    aerial_perspective_sample air = aerial_perspective_at(worldPosition);
    return color * air.transmittance + air.inScattering;
}

// The colour of a surface at worldPosition through the media its own material
// applies, in their order: the atmosphere's air, then the scene's fog.
float3 apply_air_and_fog(float3 color, float3 worldPosition, float3 cameraPosition)
{
    return apply_fog(apply_aerial_perspective(color, worldPosition), worldPosition, cameraPosition);
}

// The light the air in front of worldPosition adds to a surface there, as the
// fog in front of it leaves it. A surface blended over what lies behind it,
// which holds the same air's light already, takes its opacity's share of it.
float3 air_light(float3 worldPosition, float3 cameraPosition)
{
    return apply_air_and_fog(float3(0.0, 0.0, 0.0), worldPosition, cameraPosition) -
           apply_fog(float3(0.0, 0.0, 0.0), worldPosition, cameraPosition);
}

// The light that reaches a see-through surface at worldPosition from what
// lies behind it, whose colour as the camera sees it, behind, already holds
// the air up to it: that air taken off again, since the surface's own colour
// is seen through it as a whole.
float3 light_behind_aerial_perspective(float3 behind, float3 worldPosition)
{
    aerial_perspective_sample air = aerial_perspective_at(worldPosition);
    return max(behind - air.inScattering, 0.0) / max(air.transmittance, 1e-4);
}

#endif // AE_AERIAL_PERSPECTIVE_HLSLI
