// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "include/bindings.hlsli"
#include "include/depth_of_field.hlsli"
#include "include/fullscreen.hlsli"
#include "include/texture_size.hlsli"

// Depth of field, dilation (depth_of_field_pass): each tile takes the widest
// near-field blur among the tiles along one axis, up to the tile reach each
// way, whose blur reaches it: a tile i tiles away is at least i - 1 tiles of
// texels away. Drawn horizontally, then vertically with DILATE_VERTICAL
// defined, which spreads each blur over the square of tiles around it.

[[vk::binding(0, 0)]] Texture2D tiles;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState tiles_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
#if defined(DILATE_VERTICAL)
    const int2 axis = int2(0, 1);
#else
    const int2 axis = int2(1, 0);
#endif
    int2 tile = (int2)input.position.xy;
    int2 size = texture_size(tiles, 0);
    int reach = (int)u_dof.depth.z;
    float widest = tiles.Load(int3(tile, 0)).r;
    for (int i = 1; i <= reach; ++i)
    {
        float gap = (float)((i - 1) * DOF_TILE_SIZE);
        for (int side = -1; side <= 1; side += 2)
        {
            int2 neighbour = tile + axis * (i * side);
            if (any(neighbour < int2(0, 0)) || any(neighbour >= size))
            {
                continue;
            }
            float radius = tiles.Load(int3(neighbour, 0)).r;
            if (radius >= gap)
            {
                widest = max(widest, radius);
            }
        }
    }
    return float4(widest, 0.0, 0.0, 0.0);
}
