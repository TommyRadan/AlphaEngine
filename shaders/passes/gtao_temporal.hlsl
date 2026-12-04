// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Ground-truth ambient occlusion, stage 2 of 3
// (rendering_engine::ambient_occlusion_pass): the temporal accumulation at
// half resolution. Each texel's surface is reprojected into the previous
// frame through the camera's motion (this frame's view space to the
// previous frame's clip space), and the history texel there is blended in
// when it saw the same surface, its view depth within a few percent of
// where the surface was: the current frame weighs 1 / n of a history of
// n frames, up to rendering_engine::ambient_occlusion_history_frames
// (ambient_occlusion_current_weight). A texel whose surface was hidden, off
// screen or elsewhere starts over from the current frame, as every texel
// does after a reset (the frame's y flag 0). Writes the accumulated
// visibility, the view depth and the frame count into this frame's
// history, which the next frame reads and the upsample stage spreads to
// full resolution.

#include "include/bindings.hlsli"
#include "include/gtao.hlsli"

[[vk::binding(0, 0)]] ConstantBuffer<AmbientOcclusion> u_params;
[[vk::binding(1, 0)]] Texture2D current;
[[vk::binding(2, 0)]] Texture2D history;
[[vk::binding(3, 0)]] Texture2D sceneDepth;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> accumulated;

// Mirrors rendering_engine::ambient_occlusion_history_frames.
static const float HISTORY_FRAMES = 8.0;

// The relative view-depth difference past which a history texel saw
// another surface.
static const float DEPTH_TOLERANCE = 0.05;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    accumulated.GetDimensions(width, height);
    int2 halfSize = int2(width, height);
    int2 texel = int2(dispatch_id.xy);
    if (any(texel >= halfSize))
    {
        return;
    }
    float4 raw = current.Load(int3(texel, 0));
    if (raw.y >= GTAO_FAR || u_params.frame.y < 0.5)
    {
        accumulated[texel] = float4(raw.x, raw.y, 1.0, 1.0);
        return;
    }

    sceneDepth.GetDimensions(width, height);
    int2 fullSize = int2(width, height);
    int2 pixel = min(texel * 2, fullSize - 1);
    float2 uv = ((float2)(pixel) + 0.5) / (float2)(fullSize);
    float depth = sceneDepth.Load(int3(pixel, 0)).r;
    float3 position = gtao_view_position(u_params, uv, depth);

    float4 previous = mul(u_params.reprojection, float4(position, 1.0));
    float count = 1.0;
    float visibility = raw.x;
    if (previous.w > 1e-6)
    {
        float2 previousUv = ndc_to_uv(previous.xy / previous.w);
        int2 previousTexel = int2(floor(previousUv * (float2)(halfSize)));
        if (all(previousUv >= 0.0) && all(previousUv < 1.0))
        {
            float4 past = history.Load(int3(min(previousTexel, halfSize - 1), 0));
            // A perspective clip w is the previous frame's view depth. An
            // orthographic one carries none: the surface's depth now stands
            // in, which holds while the camera pans across its view and
            // rejects the history when it moves along it.
            bool perspective = u_params.frame.w > 0.5;
            float expected = perspective ? previous.w : raw.y;
            bool same = abs(past.y - expected) <= DEPTH_TOLERANCE * expected && past.y < GTAO_FAR;
            if (same)
            {
                count = min(past.z + 1.0, HISTORY_FRAMES);
                visibility = lerp(past.x, raw.x, 1.0 / count);
            }
        }
    }
    accumulated[texel] = float4(visibility, raw.y, count, 1.0);
}
