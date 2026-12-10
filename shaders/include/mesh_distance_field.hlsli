// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A mesh's signed distance field as the distance field atlas holds it
// (rendering_engine::distance_field_atlas, assets::mesh_distance_field): its
// grid's record, its brick table, a kept brick's entry its slot in the
// pool and a uniform brick's its one quantised value, and the pool of
// bricks, 8x8x8 samples of 8 bits, four to a word. A shader that includes it
// declares the three buffers first, as df_records, df_tables and df_bricks,
// after include/global_distance_field_layout.hlsli, which holds their structs.
// mesh_field_distance is the CPU's mesh_distance_field::distance_at.
#ifndef AE_MESH_DISTANCE_FIELD_HLSLI
#define AE_MESH_DISTANCE_FIELD_HLSLI

#include "include/global_distance_field_layout.hlsli"

static const uint DF_BRICK_SAMPLES = 8;
static const uint DF_BRICK_CELLS = 7;
static const uint DF_UNIFORM_BRICK = 0x80000000u;

// The distance at sample s of the field of record r.
float mesh_field_sample(DistanceFieldRecord r, uint3 s)
{
    uint3 brick = min(s / DF_BRICK_CELLS, r.bricks - 1);
    uint entry = df_tables[r.table + (brick.z * r.bricks.y + brick.y) * r.bricks.x + brick.x];
    uint quantised;
    if ((entry & DF_UNIFORM_BRICK) != 0)
    {
        quantised = entry & 0xffu;
    }
    else
    {
        uint3 local = s - brick * DF_BRICK_CELLS;
        uint byteIndex = entry * (DF_BRICK_SAMPLES * DF_BRICK_SAMPLES * DF_BRICK_SAMPLES) +
                         (local.z * DF_BRICK_SAMPLES + local.y) * DF_BRICK_SAMPLES + local.x;
        quantised = (df_bricks[byteIndex >> 2] >> ((byteIndex & 3u) * 8u)) & 0xffu;
    }
    return (float(quantised) / 255.0 * 2.0 - 1.0) * r.band;
}

// The distance at the point p of the field's object space, filtered
// trilinearly; a point off the grid takes the distance at the nearest
// point on it plus the way there, which never exceeds the true distance.
float mesh_field_distance(DistanceFieldRecord r, float3 p)
{
    uint3 samples = r.bricks * DF_BRICK_CELLS + 1;
    float3 gridMax = r.origin + float3(samples - 1) * r.voxelSize;
    float3 clamped = clamp(p, r.origin, gridMax);
    float3 cell = (clamped - r.origin) / r.voxelSize;
    uint3 low = min(uint3(max(floor(cell), 0.0)), samples - 2);
    float3 w = saturate(cell - float3(low));
    float c000 = mesh_field_sample(r, low);
    float c100 = mesh_field_sample(r, low + uint3(1, 0, 0));
    float c010 = mesh_field_sample(r, low + uint3(0, 1, 0));
    float c110 = mesh_field_sample(r, low + uint3(1, 1, 0));
    float c001 = mesh_field_sample(r, low + uint3(0, 0, 1));
    float c101 = mesh_field_sample(r, low + uint3(1, 0, 1));
    float c011 = mesh_field_sample(r, low + uint3(0, 1, 1));
    float c111 = mesh_field_sample(r, low + uint3(1, 1, 1));
    float x00 = lerp(c000, c100, w.x);
    float x10 = lerp(c010, c110, w.x);
    float x01 = lerp(c001, c101, w.x);
    float x11 = lerp(c011, c111, w.x);
    float d = lerp(lerp(x00, x10, w.y), lerp(x01, x11, w.y), w.z);
    return d + length(p - clamped);
}

// The world distance from the world point p to the surface of instance i,
// never more than the true distance.
float instance_field_distance(DistanceFieldInstance i, float3 p)
{
    float4 world = float4(p, 1.0);
    float3 object = float3(dot(i.worldToObject0, world), dot(i.worldToObject1, world), dot(i.worldToObject2, world));
    return mesh_field_distance(df_records[i.record], object) * i.scale;
}

#endif // AE_MESH_DISTANCE_FIELD_HLSLI
