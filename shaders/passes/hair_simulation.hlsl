// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Strand hair: the guides stepped and the render strands carried by them.
// HAIR_KERNEL picks the entry point's work:
//   0  one thread per guide: its root placed by its frame, each point
//      after it moved by its velocity, the gravity and the wind, pulled
//      toward its rest shape, put back at its rest length from the point
//      before and pushed out of the capsules (counts.w 1 puts it at rest)
//   1  one thread per render point: its rest point moved by how far its
//      guides moved from rest in their frames at their last step, then
//      placed through its guides' blended frames of this frame
//   2  one thread per guide: its points as they stepped carried from its
//      frame at its last step into its frame of this frame, the cards'
//      guides, so between steps they ride with their roots
// A dispatch wider than a row of groups runs in rows: the thread's index
// is its x plus its y times a row's threads.
// rendering_engine/hair/hair_simulation.hpp is the CPU twin of them.

struct HairParams
{
    float4 acceleration; // xyz gravity plus wind, w time step
    float4 motion;       // x damping, y root stiffness, z tip stiffness, w capsules
    uint4 counts;        // x guides, y render strands, z render points, w reset
    float4 capsules[16]; // pairs: a.xyz and radius, b.xyz
};

// A frame's four columns: mesh space into render space.
struct HairFrame
{
    float4 c0;
    float4 c1;
    float4 c2;
    float4 c3;
};

struct HairWeights
{
    uint4 guides;
    uint4 weights; // floats' bits
};

[[vk::binding(0, 0)]] ConstantBuffer<HairParams> u_hair;
[[vk::binding(1, 0)]] StructuredBuffer<HairFrame> u_frames;
[[vk::binding(2, 0)]] StructuredBuffer<float4> u_guide_rest;
[[vk::binding(3, 0)]] StructuredBuffer<uint> u_guide_offsets;
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> u_positions;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> u_previous;
[[vk::binding(6, 0)]] StructuredBuffer<float4> u_render_rest;
[[vk::binding(7, 0)]] StructuredBuffer<uint> u_render_strands;
[[vk::binding(8, 0)]] StructuredBuffer<HairWeights> u_render_weights;
[[vk::binding(9, 0)]] RWStructuredBuffer<float4> u_render_out;
[[vk::binding(10, 0)]] StructuredBuffer<HairFrame> u_step_inverse;
[[vk::binding(11, 0)]] RWStructuredBuffer<float4> u_guide_out;

// The threads in a row of groups, 65535 groups of 64.
static const uint k_row_threads = 65535u * 64u;

float3 frame_point(HairFrame frame, float3 p)
{
    return (frame.c0 * p.x + frame.c1 * p.y + frame.c2 * p.z + frame.c3).xyz;
}

float3 push_out(float3 p, float3 a, float3 b, float radius)
{
    float3 axis = b - a;
    float length_squared = dot(axis, axis);
    float t = length_squared > 0.0 ? saturate(dot(p - a, axis) / length_squared) : 0.0;
    float3 nearest = a + axis * t;
    float3 away = p - nearest;
    float distance = length(away);
    if (distance >= radius || radius <= 0.0)
    {
        return p;
    }
    if (distance <= 1e-7)
    {
        return nearest + float3(0.0, 0.0, radius);
    }
    return nearest + away * (radius / distance);
}

#if HAIR_KERNEL == 0

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint guide = id.x + id.y * k_row_threads;
    if (guide >= u_hair.counts.x)
    {
        return;
    }
    HairFrame frame = u_frames[guide];
    uint first = u_guide_offsets[guide];
    uint end = u_guide_offsets[guide + 1];
    uint count = end - first;
    if (u_hair.counts.w != 0)
    {
        for (uint r = first; r < end; ++r)
        {
            float3 at_rest = frame_point(frame, u_guide_rest[r].xyz);
            u_positions[r] = float4(at_rest, 1.0);
            u_previous[r] = float4(at_rest, 1.0);
        }
    }

    float dt = u_hair.acceleration.w;
    float3 acceleration = u_hair.acceleration.xyz * (dt * dt);
    float keep = 1.0 - u_hair.motion.x;
    uint capsules = (uint)u_hair.motion.w;

    float3 root = frame_point(frame, u_guide_rest[first].xyz);
    u_positions[first] = float4(root, 1.0);
    u_previous[first] = float4(root, 1.0);
    float3 leader = root;
    float3 leader_rest = root;
    for (uint k = 1; k < count; ++k)
    {
        uint p = first + k;
        float t = float(k) / float(count - 1);
        float4 rest = u_guide_rest[p];
        float3 position = u_positions[p].xyz;
        float3 previous = u_previous[p].xyz;

        float3 moved = position + (position - previous) * keep + acceleration;
        u_previous[p] = float4(position, 1.0);
        float stiffness = saturate(lerp(u_hair.motion.y, u_hair.motion.z, t));
        float3 target = frame_point(frame, rest.xyz);
        float3 shaped = lerp(moved, target, stiffness);
        float3 along = shaped - leader;
        float distance = length(along);
        float3 placed = distance > 1e-9 ? leader + along * (rest.w / distance) : leader + (target - leader_rest);
        for (uint c = 0; c < capsules; ++c)
        {
            float4 a = u_hair.capsules[c * 2];
            float4 b = u_hair.capsules[c * 2 + 1];
            placed = push_out(placed, a.xyz, b.xyz, a.w);
        }
        u_positions[p] = float4(placed, 1.0);
        leader = placed;
        leader_rest = target;
    }
}

#elif HAIR_KERNEL == 2

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint guide = id.x + id.y * k_row_threads;
    if (guide >= u_hair.counts.x)
    {
        return;
    }
    HairFrame frame = u_frames[guide];
    HairFrame step_inverse = u_step_inverse[guide];
    for (uint p = u_guide_offsets[guide]; p < u_guide_offsets[guide + 1]; ++p)
    {
        u_guide_out[p] = float4(frame_point(frame, frame_point(step_inverse, u_positions[p].xyz)), 1.0);
    }
}

#else

// The point at share t of the stepped guide starting at first and ending
// before end, by index.
float3 guide_at(uint first, uint end, float t)
{
    float at = saturate(t) * float(end - first - 1);
    uint below = min(first + (uint)at, end - 1);
    uint above = min(below + 1, end - 1);
    return lerp(u_positions[below].xyz, u_positions[above].xyz, at - float(below - first));
}

float3 guide_rest_at(uint first, uint end, float t)
{
    float at = saturate(t) * float(end - first - 1);
    uint below = min(first + (uint)at, end - 1);
    uint above = min(below + 1, end - 1);
    return lerp(u_guide_rest[below].xyz, u_guide_rest[above].xyz, at - float(below - first));
}

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    uint point_index = id.x + id.y * k_row_threads;
    if (point_index >= u_hair.counts.z)
    {
        return;
    }
    float4 rest = u_render_rest[point_index];
    HairWeights weights = u_render_weights[u_render_strands[point_index]];
    float3 w = asfloat(weights.weights.xyz);

    HairFrame blended;
    blended.c0 = float4(0.0, 0.0, 0.0, 0.0);
    blended.c1 = float4(0.0, 0.0, 0.0, 0.0);
    blended.c2 = float4(0.0, 0.0, 0.0, 0.0);
    blended.c3 = float4(0.0, 0.0, 0.0, 0.0);
    float3 local = rest.xyz;
    [unroll] for (uint slot = 0; slot < 3; ++slot)
    {
        uint guide = weights.guides[slot];
        HairFrame frame = u_frames[guide];
        blended.c0 += frame.c0 * w[slot];
        blended.c1 += frame.c1 * w[slot];
        blended.c2 += frame.c2 * w[slot];
        blended.c3 += frame.c3 * w[slot];
        if (w[slot] != 0.0)
        {
            uint first = u_guide_offsets[guide];
            uint end = u_guide_offsets[guide + 1];
            float3 now = frame_point(u_step_inverse[guide], guide_at(first, end, rest.w));
            local += (now - guide_rest_at(first, end, rest.w)) * w[slot];
        }
    }
    u_render_out[point_index] = float4(frame_point(blended, local), 1.0);
}

#endif
