// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// One further level of the reflection history
// (rendering_engine::screen_space_reflection_pass) from the level above it:
// the average colour of the texels each texel covers, which the roughness
// blurs the reflections through, and the nearest of their view depths,
// which the trace skips empty space by. A texel covers 2x2 texels above it
// and, along an odd edge, the extra row or column too, as
// rendering_engine::nearest_depth_levels does.

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> previous;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> target;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    target.GetDimensions(width, height);
    int2 size = int2(width, height);
    int2 texel = int2(dispatch_id.xy);
    if (any(texel >= size))
    {
        return;
    }
    previous.GetDimensions(width, height);
    int2 previousSize = int2(width, height);
    int2 first = texel * 2;
    int2 last = min(first + 1, previousSize - 1);
    if (texel.x == size.x - 1)
    {
        last.x = previousSize.x - 1;
    }
    if (texel.y == size.y - 1)
    {
        last.y = previousSize.y - 1;
    }
    float3 color = (float3)0.0;
    float nearest = 3.0e38;
    float count = 0.0;
    for (int y = first.y; y <= last.y; ++y)
    {
        for (int x = first.x; x <= last.x; ++x)
        {
            float4 above = previous[int2(x, y)];
            color += above.rgb;
            nearest = min(nearest, above.a);
            count += 1.0;
        }
    }
    target[texel] = float4(color / count, nearest);
}
