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
//                                       diffuse ambient term, dynamic global
//                                       illumination's where its screen
//                                       probes hold the fragment's pixel,
//                                       else the draw's lightmap where it has
//                                       one, else the irradiance volume the
//                                       fragment is in, else environment (the
//                                       environment's irradiance, or the
//                                       flat ambient).
//
// The data's first element is a header, the irradiance volumes' count and
// the index of their first record (rendering_engine::pack_irradiance_volume),
// each as the bits of a float; a volume's probe tiles fill a page's corner.
// A fragment inside a volume takes its eight nearest probes' irradiance
// about its normal, each weighted by nearness, by facing and by a Chebyshev
// test against the probe's visibility, so light does not leak through
// walls (assets::sample_irradiance_volume is the C++ twin).
#ifndef AE_BAKED_LIGHTING_HLSLI
#define AE_BAKED_LIGHTING_HLSLI

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/per_draw.hlsli"
#include "include/per_frame.hlsli"

[[vk::binding(BINDING_BAKED_LIGHTING_ATLAS, 0)]] Texture2DArray bakedLightmaps;
[[vk::binding(BINDING_BAKED_LIGHTING_ATLAS + BINDING_SAMPLER_OFFSET, 0)]] SamplerState bakedLightmaps_sampler;
[[vk::binding(BINDING_BAKED_LIGHTING_DATA, 0)]] StructuredBuffer<float2> u_baked_lighting_uvs;
// The screen probes' irradiance over pi at each pixel of the view, 1 in
// alpha where they hold it (rendering_engine::screen_probe_pass), or one
// texel of 0 while dynamic global illumination does not run.
[[vk::binding(BINDING_SCREEN_PROBE_IRRADIANCE, 0)]] Texture2D<float4> screenProbeIrradiance;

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

// The probes of a volume: the texels across a tile's octahedron, and with
// its border (assets/irradiance_volume.hpp).
static const float AE_PROBE_TEXELS = 8.0;
static const float AE_PROBE_TILE = 10.0;
// The floats of a volume's record, two to an element of the data.
static const uint AE_VOLUME_RECORD_ELEMENTS = 12u;
// The most volumes a fragment looks through.
static const uint AE_MAX_VOLUMES = 8u;

float2 probe_octahedral_uv(float3 d)
{
    float3 a = abs(d);
    float sum = max(a.x + a.y + a.z, 1e-8);
    float2 p = d.xy / sum;
    if (d.z < 0.0)
    {
        p = (1.0 - abs(p.yx)) * float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    }
    return p * 0.5 + 0.5;
}

float probe_visibility(float distance, float mean, float meanSquared)
{
    if (distance <= mean)
    {
        return 1.0;
    }
    float variance = abs(meanSquared - mean * mean);
    float beyond = distance - mean;
    float chebyshev = variance / max(variance + beyond * beyond, 1e-8);
    return max(chebyshev * chebyshev * chebyshev, 0.0);
}

float4 probe_tile(float page, uint tile, uint tilesAcross, float2 uv, float pageSize)
{
    float2 origin = float2(float(tile % tilesAcross), float(tile / tilesAcross)) * AE_PROBE_TILE;
    float2 texel = origin + 1.0 + saturate(uv) * AE_PROBE_TEXELS;
    return bakedLightmaps.SampleLevel(bakedLightmaps_sampler, float3(texel / pageSize, page), 0.0);
}

// The light of the first irradiance volume holding @p worldPosition, for a
// surface facing @p N; false outside every volume.
bool volume_irradiance(float3 worldPosition, float3 N, out float3 light)
{
    light = float3(0.0, 0.0, 0.0);
    float2 header = u_baked_lighting_uvs[0];
    uint count = min(asuint(header.x), AE_MAX_VOLUMES);
    uint first = asuint(header.y);
    uint width;
    uint height;
    uint layers;
    bakedLightmaps.GetDimensions(width, height, layers);
    float pageSize = float(max(width, 1u));
    for (uint v = 0u; v < count; ++v)
    {
        uint at = first + v * AE_VOLUME_RECORD_ELEMENTS;
        float4 row0 = float4(u_baked_lighting_uvs[at], u_baked_lighting_uvs[at + 1u]);
        float4 row1 = float4(u_baked_lighting_uvs[at + 2u], u_baked_lighting_uvs[at + 3u]);
        float4 row2 = float4(u_baked_lighting_uvs[at + 4u], u_baked_lighting_uvs[at + 5u]);
        float4 grid = float4(u_baked_lighting_uvs[at + 6u], u_baked_lighting_uvs[at + 7u]);
        float4 shape = float4(u_baked_lighting_uvs[at + 8u], u_baked_lighting_uvs[at + 9u]);
        float bias = u_baked_lighting_uvs[at + 10u].x;
        uint3 counts = uint3(asuint(grid.x), asuint(grid.y), asuint(grid.z));
        float page = float(asuint(grid.w));
        uint tilesAcross = max(asuint(shape.x), 1u);
        float3 size = shape.yzw;
        float4 world = float4(worldPosition, 1.0);
        float3 local = float3(dot(row0, world), dot(row1, world), dot(row2, world));
        if (any(abs(local) > size * 0.5) || any(counts < 2u))
        {
            continue;
        }
        float3 n = normalize(float3(dot(row0.xyz, N), dot(row1.xyz, N), dot(row2.xyz, N)));
        float3 p = local + n * bias;
        float3 cells = float3(counts - 1u);
        float3 g = clamp((p / size + 0.5) * cells, 0.0, cells);
        uint3 base = min(uint3(g), counts - 2u);
        float3 alpha = g - float3(base);
        float3 sum = float3(0.0, 0.0, 0.0);
        float total = 0.0;
        for (uint corner = 0u; corner < 8u; ++corner)
        {
            uint3 step = uint3(corner & 1u, (corner >> 1u) & 1u, (corner >> 2u) & 1u);
            uint3 cell = base + step;
            float3 lerps = lerp(1.0 - alpha, alpha, float3(step));
            float trilinear = lerps.x * lerps.y * lerps.z;
            uint probe = cell.x + counts.x * (cell.y + counts.y * cell.z);
            float3 probePosition = -0.5 * size + size * float3(cell) / cells;
            float3 toProbe = probePosition - p;
            float distance = length(toProbe);
            float3 direction = distance > 0.0 ? toProbe / distance : n;
            float facing = (dot(direction, n) + 1.0) * 0.5;
            float weight = facing * facing + 0.2;
            float4 moments = probe_tile(page, probe * 2u + 1u, tilesAcross, probe_octahedral_uv(-direction), pageSize);
            weight *= probe_visibility(distance, moments.x, moments.y);
            const float crush = 0.2;
            if (weight < crush)
            {
                weight *= weight * weight / (crush * crush);
            }
            weight *= trilinear;
            sum += probe_tile(page, probe * 2u, tilesAcross, probe_octahedral_uv(n), pageSize).rgb * weight;
            total += weight;
        }
        if (total > 0.0)
        {
            light = sum / total;
            return true;
        }
    }
    return false;
}

// The light the diffuse ambient term multiplies the albedo by: the
// lightmap's texel (irradiance over pi, as an environment's irradiance map
// holds it) where the fragment's draw has a lightmap, else the irradiance
// volume around it, else environment.
// The lightmap is sampled no smaller than its last level, since the page's
// smaller levels hold no part of it, and inside its square of the page,
// inset by half a texel of the coarser level sampled, so filtering never
// reaches a texel past it (rendering_engine::clamp_lightmap_uv is the C++
// twin).
// The screen probes' light at the pixel worldPosition projects to, with 1
// in alpha where they hold it; nowhere on the reduced lit path
// (AE_REDUCED_LIT, include/lit_shading.hlsli).
float4 screen_probe_light(float3 worldPosition)
{
#ifdef AE_REDUCED_LIT
    return float4(0.0, 0.0, 0.0, 0.0);
#else
    uint width;
    uint height;
    screenProbeIrradiance.GetDimensions(width, height);
    if (width <= 1u)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float4 clip = mul(u_frame.viewProjectionMatrix, float4(worldPosition, 1.0));
    if (clip.w <= 0.0)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float2 uv = ndc_to_uv(clip.xy / clip.w);
    int2 texel = int2(clamp(uv, 0.0, 1.0) * float2(width, height));
    return screenProbeIrradiance.Load(int3(min(texel, int2(width, height) - 1), 0));
#endif
}

float3 scene_diffuse_irradiance(float3 worldPosition, float3 N, float4 bakedCoord, float3 environment)
{
    float4 screenLight = screen_probe_light(worldPosition);
    if (screenLight.a > 0.5)
    {
        return screenLight.rgb;
    }
    if (bakedCoord.z < 0.0)
    {
        float3 probed;
        return volume_irradiance(worldPosition, N, probed) ? probed : environment;
    }
    float packed = round(bakedCoord.z);
    float page = floor(packed / BAKED_LEVELS);
    float lastLevel = packed - page * BAKED_LEVELS;
    uint width;
    uint height;
    uint layers;
    uint levels;
    bakedLightmaps.GetDimensions(0, width, height, layers, levels);
    // The level the sampler would pick, from how far the coordinate moves in
    // texels between neighbouring pixels, as CalculateLevelOfDetail gives
    // it: WGSL, which the WebGPU backend translates this to, has no query of
    // its own.
    float2 texelCoord = bakedCoord.xy * float2(width, height);
    float2 alongX = ddx(texelCoord);
    float2 alongY = ddy(texelCoord);
    float footprint = max(max(dot(alongX, alongX), dot(alongY, alongY)), 1e-20);
    float level = min(clamp(0.5 * log2(footprint), 0.0, float(max(levels, 1u) - 1u)), lastLevel);
    float texel = exp2(ceil(max(level, 0.0))) / float(max(width, 1u));
    float low = 0.5 * texel;
    float high = max(bakedCoord.w - 0.5 * texel, low);
    float2 uv = clamp(bakedCoord.xy, low, high);
    return bakedLightmaps.SampleLevel(bakedLightmaps_sampler, float3(uv, page), level).rgb;
}

#endif // AE_BAKED_LIGHTING_HLSLI
