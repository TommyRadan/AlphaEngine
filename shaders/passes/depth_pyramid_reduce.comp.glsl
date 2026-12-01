// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Builds one level of the depth pyramid from the level above it (see
// rendering_engine::depth_pyramid): each texel holds the farthest depth of
// the texels it covers, 2x2 of them, and, along an odd edge of the level
// above, the extra row or column that would otherwise belong to no texel,
// so every texel of the level above is under some texel of this one.

#include "include/bindings.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = BINDING_DEPTH_PYRAMID_PREVIOUS, r32f) uniform readonly image2D previous;
layout(set = 0, binding = BINDING_DEPTH_PYRAMID_TARGET, r32f) uniform writeonly image2D target;

void main()
{
    ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    ivec2 size = imageSize(target);
    if (any(greaterThanEqual(texel, size)))
    {
        return;
    }
    ivec2 previousSize = imageSize(previous);
    ivec2 first = texel * 2;
    ivec2 last = min(first + 1, previousSize - 1);
    // The last texel of a row or column takes in the odd one out.
    if (texel.x == size.x - 1)
    {
        last.x = previousSize.x - 1;
    }
    if (texel.y == size.y - 1)
    {
        last.y = previousSize.y - 1;
    }
    float farthest = 0.0;
    for (int y = first.y; y <= last.y; ++y)
    {
        for (int x = first.x; x <= last.x; ++x)
        {
            farthest = max(farthest, imageLoad(previous, ivec2(x, y)).r);
        }
    }
    imageStore(target, texel, vec4(farthest));
}
