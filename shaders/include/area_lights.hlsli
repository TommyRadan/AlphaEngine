// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Rectangle lights through linearly transformed cosines (LTC): Heitz,
// Dupuy, Hill and Neubelt, "Real-Time Polygonal-Light Shading with
// Linearly Transformed Cosines" (2016). The GGX lobe, per view angle and
// roughness, is fitted by a clamped cosine distribution transformed by a
// matrix, so its integral over a polygonal light is the clamped cosine's
// integral over the polygon transformed back: the sum over the polygon's
// edges, clipped to the upper hemisphere, of each edge's angle times the z
// of their normal, over 2 pi. The tables of those matrices are fitted to
// the BRDF of brdf.hlsli by scripts/fit_ltc.py. This file is mirrored on
// the CPU, sample for sample, by rendering_engine/lighting/ltc.hpp, which
// the unit tests check against a direct integration of the BRDF.
#ifndef AE_AREA_LIGHTS_HLSLI
#define AE_AREA_LIGHTS_HLSLI

#include "include/constants.hlsli"

// The integrals one rectangle light gives a surface point, per unit of the
// light's radiance: the diffuse one (its form factor) and the specular one
// without Fresnel (x) and weighted by Schlick's (1 - V.H)^5 (y).
struct AreaLightIntegrals
{
    float diffuse;
    float2 specular;
};

// One edge's share of the clamped cosine's integral over a polygon, times
// 2 pi: the angle between two unit vectors over its sine, times the z of
// their cross product.
float ltc_integrate_edge(float3 a, float3 b)
{
    float cosine = clamp(dot(a, b), -1.0, 1.0);
    float angle = acos(cosine);
    float sine = sqrt(max(1.0 - cosine * cosine, 1e-7));
    return (a.x * b.y - a.y * b.x) * (angle / sine);
}

// A tangent frame about N with its first axis toward V; any tangent when V
// lies along N.
void ltc_tangent_frame(float3 N, float3 V, out float3 t1, out float3 t2)
{
    float3 along = V - N * dot(V, N);
    if (dot(along, along) < 1e-12)
    {
        along = abs(N.z) < 0.999 ? cross(N, float3(0.0, 0.0, 1.0)) : cross(N, float3(1.0, 0.0, 0.0));
    }
    t1 = normalize(along);
    t2 = cross(N, t1);
}

// The integral over the quad corners[0..3] of the clamped cosine
// transformed by the inverse transform (m00, m02, m20, m22) of
// [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]], seen from position with normal N and
// view V, signed by the quad's winding.
float ltc_integrate_quad(float3 position, float3 N, float3 V, float4 inverse, float3 corners[4])
{
    float3 t1;
    float3 t2;
    ltc_tangent_frame(N, V, t1, t2);
    float3 local[4];
    [unroll] for (uint i = 0; i < 4; ++i)
    {
        float3 d = corners[i] - position;
        float x = dot(d, t1);
        float y = dot(d, t2);
        float z = dot(d, N);
        local[i] = float3(inverse.x * x + inverse.y * z, y, inverse.z * x + inverse.w * z);
    }
    // The quad clipped to the upper hemisphere: at most five vertices.
    float3 clipped[5];
    uint count = 0;
    [unroll] for (uint e = 0; e < 4; ++e)
    {
        float3 a = local[e];
        float3 b = local[(e + 1) % 4];
        if (a.z >= 0.0)
        {
            clipped[count++] = a;
        }
        if ((a.z >= 0.0) != (b.z >= 0.0))
        {
            clipped[count++] = a + (b - a) * (a.z / (a.z - b.z));
        }
    }
    if (count < 3)
    {
        return 0.0;
    }
    float sum = 0.0;
    for (uint k = 0; k < count; ++k)
    {
        sum += ltc_integrate_edge(normalize(clipped[k]), normalize(clipped[(k + 1) % count]));
    }
    return sum / (2.0 * PI);
}

// The integrals of the rectangle centred on center with half-extent axes
// halfX and halfY (emitting along cross(halfX, halfY), or from both faces
// when twoSided) at position, given the LTC cell sampled for the surface's
// roughness and N.V: its inverse transform and its magnitudes. Nothing
// reaches a point behind a one-sided rectangle.
AreaLightIntegrals rect_light_integrals(float3 position, float3 N, float3 V, float3 center, float3 halfX, float3 halfY,
                                        bool twoSided, float4 inverse, float2 magnitude)
{
    AreaLightIntegrals result;
    result.diffuse = 0.0;
    result.specular = float2(0.0, 0.0);
    if (!twoSided && dot(position - center, cross(halfX, halfY)) <= 0.0)
    {
        return result;
    }
    float3 corners[4];
    corners[0] = center - halfX - halfY;
    corners[1] = center + halfX - halfY;
    corners[2] = center + halfX + halfY;
    corners[3] = center - halfX + halfY;
    result.diffuse = abs(ltc_integrate_quad(position, N, V, float4(1.0, 0.0, 0.0, 1.0), corners));
    result.specular = abs(ltc_integrate_quad(position, N, V, inverse, corners)) * magnitude;
    return result;
}

// The point of the rectangle nearest the ray from position along the reflection
// R, clamped into the rectangle: a representative point for a specular
// lobe too cheap to integrate (the phong material's). Approximate: it
// finds the brightest point of a mirror-like lobe, not the integral of a
// rough one.
float3 rect_light_representative_point(float3 position, float3 R, float3 center, float3 halfX, float3 halfY)
{
    float3 normal = cross(halfX, halfY);
    float facing = dot(R, normal);
    float3 onPlane = center;
    if (abs(facing) > 1e-6)
    {
        float t = dot(center - position, normal) / facing;
        onPlane = position + R * max(t, 0.0);
    }
    float3 offset = onPlane - center;
    float lengthX2 = max(dot(halfX, halfX), 1e-12);
    float lengthY2 = max(dot(halfY, halfY), 1e-12);
    float u = clamp(dot(offset, halfX) / lengthX2, -1.0, 1.0);
    float v = clamp(dot(offset, halfY) / lengthY2, -1.0, 1.0);
    return center + halfX * u + halfY * v;
}

#endif // AE_AREA_LIGHTS_HLSLI
