// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the ray-traced reflections' kernels and the lit materials share
// (rendering_engine/passes/ray_traced_reflections.hpp holds the CPU twins):
// the roughness cutoff's fade, the GGX visible-normal sampling of a ray and
// the spatial filter's weight.
#ifndef AE_RAY_TRACED_REFLECTION_COMMON_HLSLI
#define AE_RAY_TRACED_REFLECTION_COMMON_HLSLI

// How much of the trace a surface of perceptual roughness takes: 1 below
// cutoff - fade, 0 at or past the cutoff, linear between.
float ray_traced_reflection_weight(float roughness, float cutoff, float fade)
{
    if (roughness >= cutoff)
    {
        return 0.0;
    }
    return saturate((cutoff - roughness) / fade);
}

// A visible normal of the GGX distribution of alpha seen from view (unit,
// in the surface's frame, z its normal), for two uniform numbers u (Heitz,
// "Sampling the GGX Distribution of Visible Normals", 2018).
float3 sample_ggx_visible_normal(float3 view, float alpha, float2 u)
{
    float3 vh = normalize(float3(alpha * view.x, alpha * view.y, view.z));
    float lengthSquared = vh.x * vh.x + vh.y * vh.y;
    float3 t1 = lengthSquared > 0.0 ? float3(-vh.y, vh.x, 0.0) / sqrt(lengthSquared) : float3(1.0, 0.0, 0.0);
    float3 t2 = cross(vh, t1);
    float r = sqrt(u.x);
    float phi = 2.0 * 3.14159265358979 * u.y;
    float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    float s = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * p2;
    float p3 = sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0));
    float3 nh = t1 * p1 + t2 * p2 + vh * p3;
    return normalize(float3(alpha * nh.x, alpha * nh.y, max(nh.z, 0.0)));
}

// The spatial filter's weight of a neighbour `distance` pixels away: a
// Gaussian of the distance times how close its view depth, normal and
// roughness are to the centre's; 0 for one with no surface.
float ray_traced_reflection_spatial_weight(float centreDepth,
                                           float3 centreNormal,
                                           float centreRoughness,
                                           float depth,
                                           float3 normal,
                                           float roughness,
                                           float distance)
{
    if (depth <= 0.0 || centreDepth <= 0.0)
    {
        return 0.0;
    }
    float spatial = exp(-(distance * distance) / 8.0);
    float depthWeight = exp(-abs(centreDepth - depth) / (0.05 * centreDepth));
    float facing = max(dot(centreNormal, normal), 0.0);
    float facing2 = facing * facing;
    float facing4 = facing2 * facing2;
    float facing8 = facing4 * facing4;
    float facing16 = facing8 * facing8;
    float roughnessWeight = exp(-abs(centreRoughness - roughness) / 0.1);
    return spatial * depthWeight * (facing16 * facing16) * roughnessWeight;
}

#endif // AE_RAY_TRACED_REFLECTION_COMMON_HLSLI
