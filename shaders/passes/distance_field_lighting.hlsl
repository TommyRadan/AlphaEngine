// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Lighting from the global distance field
// (rendering_engine::distance_field_lighting_pass): for each pixel of the
// depth pre-pass's depth, the ambient occlusion its cones see through the
// field, multiplied into the screen-space occlusion where that holds the
// same surface, and, past the shadow maps' reach, the soft shadow of a march
// toward the sun through the field. Each is written in the layout the lit
// materials read it in: the occlusion with the surface's view depth
// (include/ambient_occlusion.hlsli), the shadow with its view depth and the
// light's index (include/ray_traced_shadows.hlsli); a pixel the field does
// not shadow takes a view depth no fragment has, and keeps the shadow maps.
// The maths' CPU twins are in rendering_engine/passes/distance_field_lighting.hpp.

#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/global_distance_field_layout.hlsli"

struct LightingParams
{
    float4x4 inverseProjection;
    float4x4 viewToWorld;
    // xyz toward the light, w its index.
    float4 light;
    // x the view depth past which the field shadows, y 1 to write the
    // occlusion, z 1 to write the shadow.
    float4 settings;
    GlobalDistanceFieldParams field;
};

[[vk::binding(0, 0)]] ConstantBuffer<LightingParams> u_params;
[[vk::binding(1, 0)]] Texture2D sceneDepth;
[[vk::binding(2, 0)]] Texture2D screenOcclusion;
[[vk::binding(3, 0)]] Texture3D<float> gdf_level0;
[[vk::binding(4, 0)]] Texture3D<float> gdf_level1;
[[vk::binding(5, 0)]] Texture3D<float> gdf_level2;
[[vk::binding(6, 0)]] Texture3D<float> gdf_level3;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> occlusion;
[[vk::binding(8, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> shadow;

#define u_gdf u_params.field
#include "include/global_distance_field.hlsli"

// rendering_engine::distance_field_ao_* and distance_field_shadow_*.
static const uint AO_CONES = 6;
static const float AO_CONE_TILT = 0.7853982;
static const float AO_APERTURE = 0.577;
static const uint AO_STEPS = 5;
static const float AO_FIRST_STEP = 0.4;
static const float SHADOW_SOFTNESS = 8.0;
static const float SHADOW_REACH = 200.0;
static const uint SHADOW_STEPS = 64;
static const float SHADOW_CONTACT = 0.02;
static const float PI = 3.14159265;

// The relative view-depth difference within which the screen-space
// occlusion's texel is this pixel's surface (include/ambient_occlusion.hlsli).
static const float SAME_SURFACE = 0.02;

// The distance at p, and whether it is the reach of the level that answered:
// the field clamps every further distance to it, so it only says the space
// is at least that open (rendering_engine::distance_field_sample).
float field_distance(float3 p, out bool capped)
{
    uint level;
    float d = global_distance(p, level);
    capped = level >= GDF_LEVELS || d >= 0.99 * u_gdf.info[min(level, GDF_LEVELS - 1)].x;
    return d;
}

float3 view_position(int2 pixel, int2 size)
{
    int2 clamped = clamp(pixel, int2(0, 0), size - 1);
    float depth = sceneDepth.Load(int3(clamped, 0)).r;
    float2 uv = ((float2)(clamped) + 0.5) / (float2)(size);
    return unproject_point(u_params.inverseProjection, uv_to_ndc(uv), depth);
}

// rendering_engine::distance_field_ao_cone.
float3 ao_cone(uint cone)
{
    if (cone == 0)
    {
        return float3(0.0, 0.0, 1.0);
    }
    float around = 2.0 * PI * float(cone - 1) / float(AO_CONES - 1);
    float s = sin(AO_CONE_TILT);
    return float3(s * cos(around), s * sin(around), cos(AO_CONE_TILT));
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    occlusion.GetDimensions(width, height);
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
        occlusion[pixel] = float4(1.0, 0.0, 0.0, 1.0);
        shadow[pixel] = float4(1.0, 0.0, lightIndex, 1.0);
        return;
    }

    // The normal from the nearer neighbour on each axis, as the ray-traced
    // shadow pass takes it.
    float3 centre = view_position(pixel, size);
    float3 right = view_position(pixel + int2(1, 0), size) - centre;
    float3 left = centre - view_position(pixel - int2(1, 0), size);
    float3 down = view_position(pixel + int2(0, 1), size) - centre;
    float3 up = centre - view_position(pixel - int2(0, 1), size);
    float3 dx = abs(right.z) < abs(left.z) ? right : left;
    float3 dy = abs(down.z) < abs(up.z) ? down : up;
    float3 viewNormal = normalize(cross(dy, dx));
    if (dot(viewNormal, centre) > 0.0)
    {
        viewNormal = -viewNormal;
    }
    float viewDepth = -centre.z;
    float3 world = mul(u_params.viewToWorld, float4(centre, 1.0)).xyz;
    float3 N = normalize(mul((float3x3)u_params.viewToWorld, viewNormal));

    // Off the surface by a cell of the level that holds it, so neither the
    // cones nor the march start inside the surface's own blurred field.
    uint level;
    global_distance(world, level);
    float cell = level < GDF_LEVELS ? u_gdf.windows[level].w : 0.0;
    float3 origin = world + N * cell;

    if (u_params.settings.y > 0.5)
    {
        float visibility = 1.0;
        if (level < GDF_LEVELS)
        {
            float3 helper = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
            float3 T = normalize(cross(helper, N));
            float3 B = cross(N, T);
            float sum = 0.0;
            for (uint cone = 0; cone < AO_CONES; ++cone)
            {
                float3 local = ao_cone(cone);
                float3 direction = T * local.x + B * local.y + N * local.z;
                float coneVisibility = 1.0;
                for (uint step = 0; step < AO_STEPS; ++step)
                {
                    float t = AO_FIRST_STEP * float(1u << step);
                    bool capped;
                    float d = field_distance(origin + direction * t, capped);
                    // A capped distance is open; rendering_engine::distance_field_ao_falloff.
                    float open = capped ? 1.0 : saturate(d / (t * AO_APERTURE));
                    float falloff = 1.0 - float(step) / float(AO_STEPS);
                    coneVisibility = min(coneVisibility, 1.0 - (1.0 - open) * falloff);
                }
                sum += coneVisibility;
            }
            visibility = sum / float(AO_CONES);
        }
        float4 screen = screenOcclusion.Load(int3(pixel, 0));
        if (abs(screen.y - viewDepth) <= SAME_SURFACE * viewDepth)
        {
            visibility *= screen.x;
        }
        occlusion[pixel] = float4(visibility, viewDepth, 0.0, 1.0);
    }

    if (u_params.settings.z > 0.5)
    {
        if (viewDepth < u_params.settings.x || level >= GDF_LEVELS)
        {
            // Within the shadow maps' reach, or off the field: a view depth no
            // fragment has, so the lit materials keep the shadow maps.
            shadow[pixel] = float4(1.0, 0.0, lightIndex, 1.0);
        }
        else
        {
            // rendering_engine::distance_field_soft_shadow.
            float3 toward = u_params.light.xyz;
            float lit = 1.0;
            float t = cell;
            for (uint step = 0; step < SHADOW_STEPS && t < SHADOW_REACH; ++step)
            {
                bool capped;
                float d = field_distance(origin + toward * t, capped);
                if (d < SHADOW_CONTACT)
                {
                    lit = 0.0;
                    break;
                }
                if (!capped)
                {
                    lit = min(lit, SHADOW_SOFTNESS * d / t);
                }
                t += d;
            }
            shadow[pixel] = float4(saturate(lit), viewDepth, lightIndex, 1.0);
        }
    }
}
