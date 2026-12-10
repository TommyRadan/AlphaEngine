// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Reading the global distance field (rendering_engine::global_distance_field_volume):
// the distance from a world point (in render space) to the nearest surface
// of the placed meshes, from the finest ready level whose window holds the
// point a cell inside its edge, filtered trilinearly texel by texel (the
// r32_float levels are not filterable everywhere), or the coarsest level's
// reach where none does. A shader that includes it declares the four
// levels first, as gdf_level0 to gdf_level3 (Texture3D<float>), and the
// block, as u_gdf (a GlobalDistanceFieldParams, or a macro naming one in a
// block of its own), the layout rendering_engine::pack_global_distance_field_params
// writes.
#ifndef AE_GLOBAL_DISTANCE_FIELD_HLSLI
#define AE_GLOBAL_DISTANCE_FIELD_HLSLI

#include "include/global_distance_field_layout.hlsli"

float gdf_load(uint level, int3 cell)
{
    uint3 texel = gdf_texel(cell);
    if (level == 0)
    {
        return gdf_level0.Load(int4(texel, 0));
    }
    if (level == 1)
    {
        return gdf_level1.Load(int4(texel, 0));
    }
    if (level == 2)
    {
        return gdf_level2.Load(int4(texel, 0));
    }
    return gdf_level3.Load(int4(texel, 0));
}

// The distance at p from level `level`, between the eight cell centres
// around it.
float gdf_level_distance(uint level, float3 p)
{
    float voxel = u_gdf.windows[level].w;
    float3 cell = p / voxel - 0.5;
    int3 low = int3(floor(cell));
    float3 w = cell - float3(low);
    float c000 = gdf_load(level, low);
    float c100 = gdf_load(level, low + int3(1, 0, 0));
    float c010 = gdf_load(level, low + int3(0, 1, 0));
    float c110 = gdf_load(level, low + int3(1, 1, 0));
    float c001 = gdf_load(level, low + int3(0, 0, 1));
    float c101 = gdf_load(level, low + int3(1, 0, 1));
    float c011 = gdf_load(level, low + int3(0, 1, 1));
    float c111 = gdf_load(level, low + int3(1, 1, 1));
    return lerp(lerp(lerp(c000, c100, w.x), lerp(c010, c110, w.x), w.y),
                lerp(lerp(c001, c101, w.x), lerp(c011, c111, w.x), w.y),
                w.z);
}

// Whether level `level` is ready and its window holds p a cell inside its
// edge, where its filter reads only cells it holds.
bool gdf_level_holds(uint level, float3 p)
{
    if (u_gdf.info[level].y < 0.5)
    {
        return false;
    }
    float voxel = u_gdf.windows[level].w;
    float3 first = u_gdf.windows[level].xyz + voxel;
    float3 last = u_gdf.windows[level].xyz + (float(GDF_RESOLUTION) - 1.0) * voxel;
    return all(p >= first) && all(p <= last);
}

// The distance from p to the nearest surface, and in `level` the level it
// came from (GDF_LEVELS where none holds p).
float global_distance(float3 p, out uint level)
{
    for (level = 0; level < GDF_LEVELS; ++level)
    {
        if (gdf_level_holds(level, p))
        {
            return gdf_level_distance(level, p);
        }
    }
    return u_gdf.info[GDF_LEVELS - 1].x;
}

float global_distance(float3 p)
{
    uint level;
    return global_distance(p, level);
}

// The field's gradient at p, the direction away from the nearest surface.
float3 global_distance_normal(float3 p, uint level)
{
    float h = 0.5 * u_gdf.windows[min(level, GDF_LEVELS - 1)].w;
    uint l = min(level, GDF_LEVELS - 1);
    float3 n = float3(gdf_level_distance(l, p + float3(h, 0.0, 0.0)) - gdf_level_distance(l, p - float3(h, 0.0, 0.0)),
                      gdf_level_distance(l, p + float3(0.0, h, 0.0)) - gdf_level_distance(l, p - float3(0.0, h, 0.0)),
                      gdf_level_distance(l, p + float3(0.0, 0.0, h)) - gdf_level_distance(l, p - float3(0.0, 0.0, h)));
    float length2 = dot(n, n);
    return length2 > 1e-12 ? n * rsqrt(length2) : float3(0.0, 0.0, 1.0);
}

#ifdef GDF_INSTANCES
// The handle index plus one of the proxy whose surface is nearest the cell
// of level `level` holding p, 0 for none. A shader that defines
// GDF_INSTANCES declares the levels' instance textures first, as
// gdf_instance0 to gdf_instance3 (Texture3D<uint>).
uint global_distance_instance(float3 p, uint level)
{
    uint l = min(level, GDF_LEVELS - 1);
    int3 cell = int3(floor(p / u_gdf.windows[l].w));
    uint3 texel = gdf_texel(cell);
    if (l == 0)
    {
        return gdf_instance0.Load(int4(texel, 0));
    }
    if (l == 1)
    {
        return gdf_instance1.Load(int4(texel, 0));
    }
    if (l == 2)
    {
        return gdf_instance2.Load(int4(texel, 0));
    }
    return gdf_instance3.Load(int4(texel, 0));
}
#endif

#endif // AE_GLOBAL_DISTANCE_FIELD_HLSLI
