// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The global distance field's composition
// (rendering_engine::global_distance_field_volume): a chunk of one level,
// 8x8x8 cells, per workgroup along x, and a half of it along z per
// workgroup along y, since a whole chunk would take 512 threads where
// WebGPU's default limits allow a workgroup 256. Each cell is the least
// distance of the chunk's instances' fields at its centre, clamped to the
// level's reach, written at its world cell wrapped by the level's
// resolution, beside the handle index plus one of the proxy that gave it
// (0 where none is within reach).

#include "include/global_distance_field_layout.hlsli"

struct LevelParams
{
    float voxel;
    float reach;
    uint firstChunk;
    uint pad;
};

struct Chunk
{
    int4 chunk;
    uint4 run;
};

[[vk::binding(0, 0)]] ConstantBuffer<LevelParams> u_level;
[[vk::binding(1, 0)]] StructuredBuffer<Chunk> chunks;
[[vk::binding(2, 0)]] StructuredBuffer<uint> instanceList;
[[vk::binding(3, 0)]] StructuredBuffer<DistanceFieldInstance> instances;
[[vk::binding(4, 0)]] StructuredBuffer<DistanceFieldRecord> df_records;
[[vk::binding(5, 0)]] StructuredBuffer<uint> df_tables;
[[vk::binding(6, 0)]] StructuredBuffer<uint> df_bricks;
[[vk::binding(7, 0)]] [[vk::image_format("r32f")]] RWTexture3D<float> level;
[[vk::binding(8, 0)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> nearestInstance;

#include "include/mesh_distance_field.hlsli"

[numthreads(8, 8, 4)]
void cs_main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    Chunk chunk = chunks[u_level.firstChunk + group.x];
    int3 cell = chunk.chunk.xyz * int(GDF_CHUNK) + int3(local + uint3(0, 0, group.y * 4));
    float3 centre = (float3(cell) + 0.5) * u_level.voxel;
    float distance = u_level.reach;
    uint nearest = 0u;
    for (uint i = 0; i < chunk.run.y; ++i)
    {
        DistanceFieldInstance instance = instances[instanceList[chunk.run.x + i]];
        float d = instance_field_distance(instance, centre);
        if (d < distance)
        {
            distance = d;
            nearest = instance.proxy;
        }
    }
    level[gdf_texel(cell)] = clamp(distance, -u_level.reach, u_level.reach);
    nearestInstance[gdf_texel(cell)] = nearest;
}
