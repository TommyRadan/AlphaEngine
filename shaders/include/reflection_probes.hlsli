// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the reflection probe kernels and the lit materials share
// (rendering_engine/lighting/reflection_probes.hpp, whose comment has the
// method): the octahedral layout a probe's capture is stored in, the box
// projection and the influence of a probe, and the ReflectionProbe record,
// mirroring rendering_engine::gpu_reflection_probe. Every function matches
// its C++ twin.
#ifndef AE_REFLECTION_PROBES_HLSLI
#define AE_REFLECTION_PROBES_HLSLI

// std430, 112 bytes.
struct ReflectionProbe
{
    float4x4 worldToLocal; // world to the box's space
    float4 extents;        // xyz half extents, w blend distance
    float4 bounds;         // xyz centre, w radius of the sphere around the box
    float4 params;         // x intensity, y atlas layer
};

float2 reflection_probe_sign(float2 value)
{
    return float2(value.x >= 0.0 ? 1.0 : -1.0, value.y >= 0.0 ? 1.0 : -1.0);
}

// The texture coordinate the octahedral layout stores unit direction d at.
float2 octahedral_encode(float3 d)
{
    float l1 = abs(d.x) + abs(d.y) + abs(d.z);
    float2 p = d.xy / max(l1, 1e-20);
    if (d.z < 0.0)
    {
        p = (1.0 - abs(p.yx)) * reflection_probe_sign(p);
    }
    return p * 0.5 + 0.5;
}

// The unit direction octahedral_encode stores at uv.
float3 octahedral_decode(float2 uv)
{
    float2 p = uv * 2.0 - 1.0;
    float z = 1.0 - abs(p.x) - abs(p.y);
    float t = max(-z, 0.0);
    return normalize(float3(p - t * reflection_probe_sign(p), z));
}

// The direction from the box's centre to where a ray from localPosition
// along localDirection leaves the box; localDirection itself from outside.
float3 box_project(float3 localPosition, float3 localDirection, float3 halfExtents)
{
    if (any(abs(localPosition) > halfExtents))
    {
        return localDirection;
    }
    // The face the ray leaves through along each axis, and the distance to
    // it; an axis the ray runs parallel to never comes first.
    float3 face = select(localDirection >= 0.0, halfExtents, -halfExtents);
    float3 t = select(abs(localDirection) > 1e-8, (face - localPosition) / localDirection, 3.0e38);
    float exit = min(t.x, min(t.y, t.z));
    float3 hit = localPosition + localDirection * exit;
    float hitLength = length(hit);
    return hitLength > 1e-6 ? hit / hitLength : localDirection;
}

// How much a probe counts at localPosition: 1 deeper than blendDistance
// inside every face, falling to 0 at the faces, 0 outside.
float reflection_probe_influence(float3 localPosition, float3 halfExtents, float blendDistance)
{
    float3 inside = halfExtents - abs(localPosition);
    float depth = min(inside.x, min(inside.y, inside.z));
    if (depth < 0.0)
    {
        return 0.0;
    }
    return blendDistance <= 0.0 ? 1.0 : saturate(depth / blendDistance);
}

#endif // AE_REFLECTION_PROBES_HLSLI
