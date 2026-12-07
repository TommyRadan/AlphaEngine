// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Numbers the blocks of each emitter for one view
// (rendering_engine/particles/particle_system.hpp), a workgroup per
// emitter: an exclusive scan of its blocks' drawn counts, which
// particle_cull.hlsl wrote, gives each block the offset of its first drawn
// particle among the emitter's entries, and the total is the instance
// count of the emitter's indexed-indirect draw, whose other fields come
// from the emitter's record (a quad's six indices, or its mesh's range).

#include "include/bindings.hlsli"
#include "include/particles.hlsli"

[[vk::binding(BINDING_PARTICLE_PARAMS, 0)]] ConstantBuffer<ParticleParams> u_params;
[[vk::binding(BINDING_PARTICLE_EMITTERS, 0)]] StructuredBuffer<Emitter> u_emitters;
[[vk::binding(BINDING_PARTICLE_BLOCK_COUNTS, 0)]] StructuredBuffer<uint> u_block_counts;
[[vk::binding(BINDING_PARTICLE_BLOCK_OFFSETS, 0)]] RWStructuredBuffer<uint> u_block_offsets;
[[vk::binding(BINDING_PARTICLE_ARGS, 0)]] RWStructuredBuffer<uint> u_args;

groupshared uint s_scan[PARTICLE_BLOCK_SIZE];

[numthreads(PARTICLE_BLOCK_SIZE, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint emitter = group.x;
    if (emitter >= u_params.counts.y)
    {
        return;
    }
    Emitter e = u_emitters[emitter];
    uint first = e.info.w;
    uint blocks = e.layout.x;

    uint running = 0u;
    for (uint start = 0u; start < blocks; start += PARTICLE_BLOCK_SIZE)
    {
        uint block = start + lane;
        uint count = block < blocks ? u_block_counts[first + block] : 0u;
        s_scan[lane] = count;
        GroupMemoryBarrierWithGroupSync();
        for (uint offset = 1u; offset < PARTICLE_BLOCK_SIZE; offset <<= 1)
        {
            uint value = lane >= offset ? s_scan[lane - offset] : 0u;
            GroupMemoryBarrierWithGroupSync();
            s_scan[lane] += value;
            GroupMemoryBarrierWithGroupSync();
        }
        if (block < blocks)
        {
            u_block_offsets[first + block] = running + s_scan[lane] - count;
        }
        running += s_scan[PARTICLE_BLOCK_SIZE - 1u];
        GroupMemoryBarrierWithGroupSync();
    }

    if (lane == 0u)
    {
        uint record = emitter * 5u;
        u_args[record + 0u] = e.draw.x;
        u_args[record + 1u] = running;
        u_args[record + 2u] = e.draw.y;
        u_args[record + 3u] = e.draw.z;
        u_args[record + 4u] = 0u;
    }
}
