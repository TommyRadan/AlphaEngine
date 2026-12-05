// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The baked lighting a lit material reads its diffuse ambient from
// (rendering_engine/lighting/baked_lighting.hpp): the lightmap pages, a
// texture array in the scene's set 0 at BINDING_BAKED_LIGHTING_ATLAS, and
// the baked lighting data at BINDING_BAKED_LIGHTING_DATA, which holds every
// lightmapped geometry's lightmap UVs. A lightmapped draw's record
// (include/per_draw.hlsli) names its page, the last level its lightmap fills
// and where its UVs start, so the vertex stage finds its UV by vertex index
// and the geometry needs no vertex stream for it.
//
// Every lit material, a generated one included, reads it the same way:
//   BAKED_LIGHTING_VERTEX_INPUT         a member of its vertex input struct
//                                       (the vertex index);
//   BAKED_LIGHTING_VARYING              a member of the struct the vertex
//                                       stage returns and the fragment stage
//                                       takes;
//   baked_lighting_vertex(draw, input, output)
//                                       in the vertex stage, with its
//                                       DrawData, its input and its output;
//   scene_diffuse_irradiance(worldPosition, N, BAKED_LIGHTING_COORD(input), environment)
//                                       in the fragment stage: the light the
//                                       albedo is multiplied by for the
//                                       diffuse ambient term, the draw's
//                                       lightmap where it has one, else
//                                       environment (the environment's
//                                       irradiance, or the flat ambient).
#ifndef AE_BAKED_LIGHTING_HLSLI
#define AE_BAKED_LIGHTING_HLSLI

#include "include/bindings.hlsli"
#include "include/per_draw.hlsli"

[[vk::binding(BINDING_BAKED_LIGHTING_ATLAS, 0)]] Texture2DArray bakedLightmaps;
[[vk::binding(BINDING_BAKED_LIGHTING_ATLAS + BINDING_SAMPLER_OFFSET, 0)]] SamplerState bakedLightmaps_sampler;
[[vk::binding(BINDING_BAKED_LIGHTING_DATA, 0)]] StructuredBuffer<float2> u_baked_lighting_uvs;

// draw_data_flags::lightmapped (renderables/draw_data.hpp).
static const uint DRAW_FLAG_LIGHTMAPPED = 4u;

#define BAKED_LIGHTING_VERTEX_INPUT uint ae_vertex_id : SV_VertexID;
#define BAKED_LIGHTING_VARYING \
    [[vk::location(BINDING_BAKED_LIGHTING_LOCATION)]] float4 ae_baked_coord : AE_BAKED_LIGHTING;
#define baked_lighting_vertex(draw, input, output) \
    output.ae_baked_coord = baked_lighting_coord(draw, input.ae_vertex_id);
#define BAKED_LIGHTING_COORD(input) input.ae_baked_coord

// The levels a page can have past its first: a lightmap's last level, packed
// beside its page, is below this.
static const float BAKED_LEVELS = 16.0;

// A vertex's baked lighting coordinates: its UV on its lightmap's page (xy),
// the page times BAKED_LEVELS plus the page's last level the lightmap fills
// (z), and the share of the page the lightmap fills (w); z is -1 for a draw
// without a lightmap. z and w are the same at every vertex of the draw, so
// they interpolate to themselves.
float4 baked_lighting_coord(DrawData draw, uint vertexIndex)
{
    if ((draw.joints.w & DRAW_FLAG_LIGHTMAPPED) == 0u)
    {
        return float4(0.0, 0.0, -1.0, 0.0);
    }
    float2 uv = u_baked_lighting_uvs[draw.lightmap.z + vertexIndex];
    return float4(uv * draw.lightmapScaleOffset.xy + draw.lightmapScaleOffset.zw,
                  float(draw.lightmap.x) * BAKED_LEVELS + float(draw.lightmap.y),
                  asfloat(draw.lightmap.w));
}

// The light the diffuse ambient term multiplies the albedo by: the
// lightmap's texel (irradiance over pi, as an environment's irradiance map
// holds it) where the fragment's draw has a lightmap, else environment.
// The lightmap is sampled no smaller than its last level, since the page's
// smaller levels hold no part of it, and inside its square of the page,
// inset by half a texel of the coarser level sampled, so filtering never
// reaches a texel past it (rendering_engine::clamp_lightmap_uv is the C++
// twin).
float3 scene_diffuse_irradiance(float3 worldPosition, float3 N, float4 bakedCoord, float3 environment)
{
    if (bakedCoord.z < 0.0)
    {
        return environment;
    }
    float packed = round(bakedCoord.z);
    float page = floor(packed / BAKED_LEVELS);
    float lastLevel = packed - page * BAKED_LEVELS;
    float level = min(bakedLightmaps.CalculateLevelOfDetail(bakedLightmaps_sampler, bakedCoord.xy), lastLevel);
    uint width;
    uint height;
    uint layers;
    bakedLightmaps.GetDimensions(width, height, layers);
    float texel = exp2(ceil(max(level, 0.0))) / float(max(width, 1u));
    float low = 0.5 * texel;
    float high = max(bakedCoord.w - 0.5 * texel, low);
    float2 uv = clamp(bakedCoord.xy, low, high);
    return bakedLightmaps.SampleLevel(bakedLightmaps_sampler, float3(uv, page), level).rgb;
}

#endif // AE_BAKED_LIGHTING_HLSLI
