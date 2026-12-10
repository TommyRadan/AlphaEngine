// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The variable-rate shading pass's classification
// (rendering_engine/variable_rate_shading.hpp, whose
// classify_shading_rate_tile is its CPU twin): one workgroup per tile of
// the scene, each thread measuring the pixels of the tile at its own
// offset, eight apart, then thread 0 folding the group's measures into the
// tile's rate. Along each axis the largest step of perceptual luminance
// between neighbouring pixels of the tile is held against the threshold,
// which grows with the fastest motion in the tile; a side halves under it
// and quarters, with the 4x rates allowed, under a quarter of it.
//
// The rate, encoded as gpu::shading_rate, is ORed into its byte of a
// buffer of four texels a word, which the pass then copies into the
// r8_uint shading rate image. The motion vectors are UV displacements
// (passes/post/velocity_pass.hpp), read only when the pass has them
// (u_params.flags.x).

struct VariableRateShading
{
    // The tile size in pixels, the scene's width and height in pixels,
    // and its width in tiles.
    float4 size;
    // The tile count down, the contrast threshold, the motion scale and
    // whether the 4x rates are allowed (1) or not (0).
    float4 thresholds;
    // Whether motion vectors are bound (x), then unused.
    float4 flags;
};

[[vk::binding(0, 0)]] ConstantBuffer<VariableRateShading> u_params;
[[vk::binding(1, 0)]] Texture2D sceneColor;
[[vk::binding(2, 0)]] Texture2D velocity;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> rates;

static const uint AE_VRS_GROUP = 8u;
static const uint AE_VRS_THREADS = AE_VRS_GROUP * AE_VRS_GROUP;

groupshared float g_step_x[AE_VRS_THREADS];
groupshared float g_step_y[AE_VRS_THREADS];
groupshared float g_motion[AE_VRS_THREADS];

float vrs_luma(uint2 pixel)
{
    float3 color = sceneColor.Load(int3(int2(pixel), 0)).rgb;
    float luminance = max(dot(color, float3(0.2126, 0.7152, 0.0722)), 0.0);
    return sqrt(luminance / (1.0 + luminance));
}

uint vrs_side(float step, float threshold, bool allow4x4)
{
    if (allow4x4 && step < 0.25 * threshold)
    {
        return 2u;
    }
    return step < threshold ? 1u : 0u;
}

[numthreads(8, 8, 1)]
void cs_main(uint3 group_id : SV_GroupID, uint3 thread_id : SV_GroupThreadID, uint thread_index : SV_GroupIndex)
{
    uint tile = uint(u_params.size.x);
    uint2 extent = uint2(u_params.size.y, u_params.size.z);
    uint2 origin = group_id.xy * tile;

    float stepX = 0.0;
    float stepY = 0.0;
    float motion = 0.0;
    for (uint y = thread_id.y; y < tile; y += AE_VRS_GROUP)
    {
        for (uint x = thread_id.x; x < tile; x += AE_VRS_GROUP)
        {
            uint2 pixel = origin + uint2(x, y);
            if (pixel.x >= extent.x || pixel.y >= extent.y)
            {
                continue;
            }
            float here = vrs_luma(pixel);
            if (x + 1u < tile && pixel.x + 1u < extent.x)
            {
                stepX = max(stepX, abs(vrs_luma(pixel + uint2(1u, 0u)) - here));
            }
            if (y + 1u < tile && pixel.y + 1u < extent.y)
            {
                stepY = max(stepY, abs(vrs_luma(pixel + uint2(0u, 1u)) - here));
            }
            if (u_params.flags.x > 0.5)
            {
                float2 moved = velocity.Load(int3(int2(pixel), 0)).xy * float2(extent);
                motion = max(motion, length(moved));
            }
        }
    }
    g_step_x[thread_index] = stepX;
    g_step_y[thread_index] = stepY;
    g_motion[thread_index] = motion;
    GroupMemoryBarrierWithGroupSync();

    if (thread_index != 0u)
    {
        return;
    }
    for (uint i = 1u; i < AE_VRS_THREADS; ++i)
    {
        stepX = max(stepX, g_step_x[i]);
        stepY = max(stepY, g_step_y[i]);
        motion = max(motion, g_motion[i]);
    }
    float threshold = u_params.thresholds.y * (1.0 + u_params.thresholds.z * motion);
    bool allow4x4 = u_params.thresholds.w > 0.5;
    uint sideX = vrs_side(stepX, threshold, allow4x4);
    uint sideY = vrs_side(stepY, threshold, allow4x4);
    // 1x4 and 4x1 are no rate: the long side gives up a step.
    if (sideX == 0u && sideY == 2u)
    {
        sideY = 1u;
    }
    if (sideY == 0u && sideX == 2u)
    {
        sideX = 1u;
    }
    uint rate = (sideX << 2u) | sideY;
    uint texel = group_id.y * uint(u_params.size.w) + group_id.x;
    InterlockedOr(rates[texel >> 2u], rate << ((texel & 3u) * 8u));
}
