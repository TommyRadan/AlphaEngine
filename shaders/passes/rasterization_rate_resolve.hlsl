// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The resolve of a scene drawn through a rasterization rate map
// (rendering_engine/passes/post/variable_rate_shading_pass.hpp): a
// fullscreen triangle over the view's scene colour and depth, each pixel
// taking the colour and depth of the physical texel the map put it at.
// The mapping is separable, so it comes as two tables in one buffer
// (rendering_engine::pack_rate_map_mapping): the screen's width, then
// the physical x of each screen column's centre, then the physical y of
// each row's. A coarse zone's pixels share a physical texel, which is
// the coarser shading the map bought.

#include "include/fullscreen.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> physicalColor;
[[vk::binding(1, 0)]] Texture2D<float> physicalDepth;
[[vk::binding(2, 0)]] StructuredBuffer<float> mapping;

struct resolved
{
    float4 color : SV_Target0;
    float depth : SV_Depth;
};

resolved ps_main(fullscreen_varyings input)
{
    uint2 pixel = uint2(input.position.xy);
    uint width = uint(mapping[0]);
    int2 texel = int2(mapping[1u + pixel.x], mapping[1u + width + pixel.y]);
    resolved output;
    output.color = physicalColor.Load(int3(texel, 0));
    output.depth = physicalDepth.Load(int3(texel, 0));
    return output;
}
