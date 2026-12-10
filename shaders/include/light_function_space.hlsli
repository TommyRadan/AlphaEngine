// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The mapping between a light's space and a layer of the light-function
// atlas, shared by the stages that draw a layer
// (include/light_function_stages.hlsli) and the lighting that reads it
// (include/lights.hlsli); rendering_engine/lighting/light_functions.hpp has
// the CPU twins. A direction is in the light's frame: x its forward axis,
// y its tangent, z cross(forward, tangent).
//
// - A spot light's layer is the square across its cone, seen from the
//   light: a direction d stands at 0.5 + 0.5 (d.y, d.z) / (d.x tan(outer)).
// - A point light's layer holds every direction, in the octahedral layout
//   around its forward axis.
// - A directional light's layer is one tile of its plane, repeated: a
//   point stands at the fractions of its distances along the tangent and
//   the third axis over the tile's size.
#ifndef AE_LIGHT_FUNCTION_SPACE_HLSLI
#define AE_LIGHT_FUNCTION_SPACE_HLSLI

static const int LIGHT_FUNCTION_SPOT = 0;
static const int LIGHT_FUNCTION_POINT = 1;
static const int LIGHT_FUNCTION_DIRECTIONAL = 2;

// The octahedral layout of a unit direction d: [0, 1] square.
float2 light_function_octahedral(float3 d)
{
    float3 n = d / (abs(d.x) + abs(d.y) + abs(d.z));
    float2 p = n.yz;
    if (n.x < 0.0)
    {
        p = (1.0 - abs(p.yx)) * float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    }
    return p * 0.5 + 0.5;
}

// The unit direction at uv of the octahedral layout.
float3 light_function_octahedral_direction(float2 uv)
{
    float2 p = uv * 2.0 - 1.0;
    float3 n = float3(1.0 - abs(p.x) - abs(p.y), p.x, p.y);
    if (n.x < 0.0)
    {
        n.yz = (1.0 - abs(n.zy)) * float2(n.y >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(n);
}

// The place in its layer of the direction d (in the light's frame) from a
// spot or point light.
float2 light_function_uv(int kind, float3 d, float tanOuter)
{
    if (kind == LIGHT_FUNCTION_SPOT)
    {
        return 0.5 + 0.5 * d.yz / max(d.x * tanOuter, 1e-6);
    }
    return light_function_octahedral(d);
}

// The direction from the light, in its frame, that the place uv of its
// layer stands for; a directional light's is its forward axis.
float3 light_function_direction(int kind, float2 uv, float tanOuter)
{
    if (kind == LIGHT_FUNCTION_SPOT)
    {
        float2 p = (uv * 2.0 - 1.0) * tanOuter;
        return normalize(float3(1.0, p.x, p.y));
    }
    if (kind == LIGHT_FUNCTION_POINT)
    {
        return light_function_octahedral_direction(uv);
    }
    return float3(1.0, 0.0, 0.0);
}

#endif // AE_LIGHT_FUNCTION_SPACE_HLSLI
