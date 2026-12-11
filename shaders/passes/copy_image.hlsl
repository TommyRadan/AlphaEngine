// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Copies an image into an rgba16f image of the same size, texel for texel:
// the copy frame generator's image (rendering_engine/passes/post/
// copy_frame_generator.hpp).

[[vk::binding(0, 0)]] Texture2D<float4> source;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> destination;

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    destination.GetDimensions(width, height);
    if (id.x < width && id.y < height)
    {
        destination[id.xy] = source[id.xy];
    }
}
