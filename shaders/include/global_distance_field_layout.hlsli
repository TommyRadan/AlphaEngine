// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The global distance field's layout, shared by the kernel that composes it
// and the passes that read it: the clipmap's sizes
// (rendering_engine/lighting/global_distance_field.hpp), the texel a world
// cell lives at, and the records of the mesh fields it is composed from
// (rendering_engine::gpu_distance_field_record and
// gpu_distance_field_instance).
#ifndef AE_GLOBAL_DISTANCE_FIELD_LAYOUT_HLSLI
#define AE_GLOBAL_DISTANCE_FIELD_LAYOUT_HLSLI

static const uint GDF_LEVELS = 4;
static const uint GDF_RESOLUTION = 64;
static const uint GDF_CHUNK = 8;

// The texel of world cell `cell` in its level's texture: each coordinate
// wrapped by the resolution (rendering_engine::cell_texel).
uint3 gdf_texel(int3 cell)
{
    int3 r = int3(GDF_RESOLUTION, GDF_RESOLUTION, GDF_RESOLUTION);
    return uint3(((cell % r) + r) % r);
}

struct DistanceFieldRecord
{
    float3 origin;
    float voxelSize;
    uint3 bricks;
    float band;
    uint table;
    // Three words, not a uint3, so the record keeps std430's 48 bytes.
    uint pad0;
    uint pad1;
    uint pad2;
};

struct DistanceFieldInstance
{
    float4 worldToObject0;
    float4 worldToObject1;
    float4 worldToObject2;
    float scale;
    uint record;
    // Its proxy's handle index plus one (0 for none).
    uint proxy;
    uint pad;
};

// The block the passes that read the field take its levels in
// (rendering_engine::pack_global_distance_field_params).
struct GlobalDistanceFieldParams
{
    // Per level: the window's first corner in xyz and the cell in w.
    float4 windows[GDF_LEVELS];
    // Per level: its reach in x and 1 in y while it is ready.
    float4 info[GDF_LEVELS];
};

#endif // AE_GLOBAL_DISTANCE_FIELD_LAYOUT_HLSLI
