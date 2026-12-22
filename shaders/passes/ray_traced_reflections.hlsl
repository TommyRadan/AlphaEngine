// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The ray-traced reflections' trace (rendering_engine::ray_traced_reflection_pass):
// for each pixel of the surface target whose roughness is below the cutoff,
// one ray along the view direction reflected about a half vector drawn from
// the GGX distribution of its roughness (include/ray_traced_reflection_common.hlsli),
// from its surface through the scene's acceleration structure. A hit is lit
// as the dynamic irradiance volumes light theirs: its surface's emission and
// the frame's lights' direct light at it, each tested with a shadow ray,
// times its albedo over pi, with the ambient lights and the environment's
// irradiance at it times its albedo, and the environment along the hit's
// own mirror direction times its reflectance, the hit's normal its triangle's; a hit on the
// back of a triangle counts as a miss. Writes the radiance in rgb and 1 in a for a hit, 0 for a miss or
// a pixel that traces nothing, which the lit materials read as no hit and
// take the probes' and the environment's reflection for.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/ray_traced_reflection_common.hlsli"
#include "include/ray_tracing_masks.hlsli"
#include "include/surface_target.hlsli"
#include "include/traced_lights.hlsli"

// The pass's parameters, 208 bytes, matching pack_ray_traced_reflection_params:
//     0   float4x4 inverseProjection  clip to view space (jittered, as rasterised)
//    64   float4x4 viewToWorld        the camera's world matrix
//   128   float4 frame                x the seed, y the light count (as bits), z the cutoff, w its fade
//   144   float4 ray                  x normal offset per unit of view depth, y least offset, z length
//   160   float4 ambient              rgb the ambient lights' sum, w 1 where the environment lights a hit
struct Params
{
    float4x4 inverseProjection;
    float4x4 viewToWorld;
    float4 frame;
    float4 ray;
    float4 ambient;
};

// An instance of the ray-tracing scene (rendering_engine::ray_tracing_surface).
struct Surface
{
    float4 normalRow0;
    float4 normalRow1;
    float4 normalRow2;
    float3 albedo;
    uint firstTriangle;
    float3 emission;
    // F0 in rgb and the perceptual roughness in a, unorm8 each
    // (rendering_engine::pack_ray_tracing_reflectance).
    uint reflectance;
};

[[vk::binding(0, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(2, 0)]] Texture2D surfaceTarget;
[[vk::binding(3, 0)]] RaytracingAccelerationStructure u_scene;
[[vk::binding(4, 0)]] StructuredBuffer<Surface> u_surfaces;
[[vk::binding(5, 0)]] StructuredBuffer<float4> u_normals;
[[vk::binding(6, 0)]] StructuredBuffer<TracedLight> u_lights;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> reflection;
[[vk::binding(8, 0)]] TextureCube environmentIrradiance;
[[vk::binding(8 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState environmentIrradiance_sampler;
[[vk::binding(9, 0)]] TextureCube environmentSpecular;
[[vk::binding(9 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState environmentSpecular_sampler;

bool occluded(float3 origin, float3 direction, float far)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = far;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_CASTERS, ray);
    while (query.Proceed())
    {
    }
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    reflection.GetDimensions(width, height);
    int2 pixel = int2(dispatch_id.xy);
    if (any(pixel >= int2(width, height)))
    {
        return;
    }
    float4 texel = surfaceTarget.Load(int3(pixel, 0));
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    float cutoff = u_params.frame.z;
    if (texel.w < 0.5 || texel.z >= cutoff || depth_is_background(depth))
    {
        reflection[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float3 N = surface_normal_decode(texel.xy);
    float roughness = texel.z;

    float2 uv = ((float2)(pixel) + 0.5) / float2(width, height);
    float3 viewPosition = unproject_point(u_params.inverseProjection, uv_to_ndc(uv), depth);
    float3 worldPosition = mul(u_params.viewToWorld, float4(viewPosition, 1.0)).xyz;
    // The camera's position, the world matrix's translation.
    float3 eye = float3(u_params.viewToWorld[0].w, u_params.viewToWorld[1].w, u_params.viewToWorld[2].w);
    float3 V = normalize(eye - worldPosition);

    // The surface's frame, z its normal.
    float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 T = normalize(cross(up, N));
    float3 B = cross(N, T);
    float3 localView = float3(dot(V, T), dot(V, B), dot(V, N));
    if (localView.z <= 0.0)
    {
        reflection[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    uint state = pcg(asuint(u_params.frame.x) ^ pcg(uint(pixel.y) * width + uint(pixel.x)));
    float2 u = float2(next_random(state), next_random(state));
    float alpha = max(roughness * roughness, 1e-3);
    float3 H = sample_ggx_visible_normal(localView, alpha, u);
    float3 localRay = 2.0 * dot(localView, H) * H - localView;
    if (localRay.z <= 0.0)
    {
        reflection[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float3 direction = normalize(T * localRay.x + B * localRay.y + N * localRay.z);

    float viewDepth = -viewPosition.z;
    float offset = max(u_params.ray.y, u_params.ray.x * viewDepth);
    float reach = u_params.ray.z;
    RayDesc ray;
    ray.Origin = worldPosition + N * offset;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_CASTERS, ray);
    while (query.Proceed())
    {
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
        reflection[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    Surface surface = u_surfaces[query.CommittedInstanceID()];
    float3 objectNormal = u_normals[surface.firstTriangle + query.CommittedPrimitiveIndex()].xyz;
    float3 n = normalize(float3(dot(surface.normalRow0.xyz, objectNormal),
                                dot(surface.normalRow1.xyz, objectNormal),
                                dot(surface.normalRow2.xyz, objectNormal)));
    // A ray that meets the back of a triangle left its surface into the
    // mesh: reflected about the smoothed shading normal near a silhouette,
    // it points below the facet it starts on and meets the inside of its
    // own mesh. That is no reflection, so it counts as a miss, which the
    // probes and the environment fill.
    if (dot(n, direction) > 0.0)
    {
        reflection[pixel] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float3 p = ray.Origin + direction * query.CommittedRayT();
    float3 light = float3(0.0, 0.0, 0.0);
    uint lights = asuint(u_params.frame.y);
    for (uint i = 0u; i < lights; ++i)
    {
        float3 arriving;
        float3 toLight;
        float far;
        if (traced_light_arriving(u_lights[i], p, n, state, arriving, toLight, far) &&
            !occluded(p + n * u_params.ray.y, toLight, far - u_params.ray.y))
        {
            light += arriving;
        }
    }
    // The ambient a lit material takes: the ambient lights and the
    // environment's irradiance at the hit's normal; and what the hit
    // reflects in turn, the environment along its own mirror direction at
    // its roughness, by its reflectance, so a metal shows its surroundings.
    float4 reflectance = float4((surface.reflectance >> uint4(0u, 8u, 16u, 24u)) & 0xffu) / 255.0;
    float3 ambient = u_params.ambient.rgb;
    float3 specular = reflectance.rgb * u_params.ambient.rgb;
    if (u_params.ambient.w > 0.5)
    {
        ambient += environmentIrradiance.SampleLevel(environmentIrradiance_sampler, n, 0.0).rgb;
        uint size;
        uint ignored;
        uint levels;
        environmentSpecular.GetDimensions(0, size, ignored, levels);
        float3 mirror = reflect(direction, n);
        specular = reflectance.rgb *
                   environmentSpecular.SampleLevel(environmentSpecular_sampler, mirror, reflectance.a * float(levels - 1)).rgb;
    }
    reflection[pixel] = float4(surface.emission + surface.albedo * (light / PI + ambient) + specular, 1.0);
}
