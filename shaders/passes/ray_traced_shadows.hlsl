// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The sun's ray-traced shadow (rendering_engine::ray_traced_shadow_pass):
// for each pixel of the depth the pre-pass laid down, one ray from the
// surface toward the shadow-casting directional light through the scene's
// acceleration structure. The surface's position comes from the depth
// through the inverse of the projection it was rasterised with, its normal
// from its neighbours' positions; the ray starts a little off the surface
// along that normal, so the surface does not shadow itself, and a surface
// facing away from the light is in shadow without a ray. Writes whether the
// surface sees the light, its view depth and the light's index, which the lit
// materials compare their own with before they take it
// (include/ray_traced_shadows.hlsli).

#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/ray_tracing_masks.hlsli"

// The pass's parameters, 160 bytes, matching ray_traced_shadow_pass:
//     0   float4x4 inverseProjection  clip to view space (jittered, as rasterised)
//    64   float4x4 viewToWorld        the camera's world matrix
//   128   float4 light                xyz toward the light (world, unit), w its index
//   144   float4 settings             x normal offset per unit of view depth,
//                                     y least normal offset, z ray length
struct RayTracedShadows
{
    float4x4 inverseProjection;
    float4x4 viewToWorld;
    float4 light;
    float4 settings;
};

[[vk::binding(0, 0)]] ConstantBuffer<RayTracedShadows> u_params;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(2, 0)]] RaytracingAccelerationStructure scene;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> shadow;

// The view-space position of the surface at pixel, or of the far plane.
float3 view_position(int2 pixel, int2 size)
{
    int2 clamped = clamp(pixel, int2(0, 0), size - 1);
    float depth = sceneDepth.Load(int3(clamped, 0)).r;
    float2 uv = ((float2)(clamped) + 0.5) / (float2)(size);
    return unproject_point(u_params.inverseProjection, uv_to_ndc(uv), depth);
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    shadow.GetDimensions(width, height);
    int2 size = int2(width, height);
    int2 pixel = int2(dispatch_id.xy);
    if (any(pixel >= size))
    {
        return;
    }
    float lightIndex = u_params.light.w;
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    if (depth_is_background(depth))
    {
        // No surface: a view depth no fragment has.
        shadow[pixel] = float4(1.0, 0.0, lightIndex, 1.0);
        return;
    }

    // The normal from the nearer neighbour on each axis, so an edge's
    // pixel takes its own surface's slope rather than the step to another.
    float3 centre = view_position(pixel, size);
    float3 right = view_position(pixel + int2(1, 0), size) - centre;
    float3 left = centre - view_position(pixel - int2(1, 0), size);
    float3 down = view_position(pixel + int2(0, 1), size) - centre;
    float3 up = centre - view_position(pixel - int2(0, 1), size);
    float3 dx = abs(right.z) < abs(left.z) ? right : left;
    float3 dy = abs(down.z) < abs(up.z) ? down : up;
    float3 viewNormal = normalize(cross(dy, dx));
    // Toward the camera, whatever the winding of the two differences.
    if (dot(viewNormal, centre) > 0.0)
    {
        viewNormal = -viewNormal;
    }
    float viewDepth = -centre.z;
    float3 worldPosition = mul(u_params.viewToWorld, float4(centre, 1.0)).xyz;
    float3 worldNormal = normalize(mul((float3x3)u_params.viewToWorld, viewNormal));
    float3 L = u_params.light.xyz;

    float lit = 0.0;
    if (dot(worldNormal, L) > 0.0)
    {
        float offset = max(u_params.settings.y, u_params.settings.x * viewDepth);
        RayDesc ray;
        ray.Origin = worldPosition + worldNormal * offset;
        ray.Direction = L;
        ray.TMin = 0.0;
        ray.TMax = u_params.settings.z;
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> query;
        query.TraceRayInline(scene, 0, RAY_TRACING_CASTERS, ray);
        while (query.Proceed())
        {
        }
        lit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
    }
    shadow[pixel] = float4(lit, viewDepth, lightIndex, 1.0);
}
