// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// One step of the bitonic sort that orders a sorted emitter's entries
// back to front, by descending key (rendering_engine/particles/packed_particles.hpp,
// plan_particle_sort, whose C++ twin apply_particle_sort_step the unit
// tests check the plan with). A workgroup takes one chunk of 512 entries
// of one emitter, an invocation one pair of them:
//
// - mode 0 sorts each chunk in shared memory, every step of sequences of
//   2 to 512, the chunks alternating in direction;
// - mode 1 is one step across chunks: entries j apart in sequences of k;
// - mode 2 is every step of sequences of k from entries 256 apart down to
//   1, which stay inside a chunk, in shared memory.
//
// An emitter with fewer entries than a step's sequences has no part in it.

#include "include/bindings.hlsli"
#include "include/particles.hlsli"

[[vk::binding(BINDING_PARTICLE_PARAMS, 0)]] ConstantBuffer<ParticleParams> u_params;
[[vk::binding(BINDING_PARTICLE_EMITTERS, 0)]] StructuredBuffer<Emitter> u_emitters;
[[vk::binding(BINDING_PARTICLE_ENTRIES, 0)]] RWStructuredBuffer<uint2> u_entries;
[[vk::binding(BINDING_PARTICLE_SORT_CHUNKS, 0)]] StructuredBuffer<uint2> u_sort_chunks;

#define PARTICLE_SORT_PRESORT 0u
#define PARTICLE_SORT_GLOBAL 1u
#define PARTICLE_SORT_MERGE 2u

groupshared uint2 s_entries[PARTICLE_SORT_CHUNK];

// The lower index of pair `pair` of a step over entries `j` apart: the
// pair's index with a 0 bit put in at j's place.
uint pair_low(uint pair, uint j)
{
    return ((pair & ~(j - 1u)) << 1) | (pair & (j - 1u));
}

// Whether a and b, the lower and the higher entry of a pair in a sequence
// sorted descending (or ascending), are out of order.
bool out_of_order(uint2 a, uint2 b, bool descending)
{
    return descending ? a.x < b.x : a.x > b.x;
}

// One step inside the chunk whose first entry is `first`, in shared memory.
void local_step(uint lane, uint first, uint k, uint j)
{
    uint low = pair_low(lane, j);
    uint high = low | j;
    bool descending = ((first + low) & k) == 0u;
    uint2 a = s_entries[low];
    uint2 b = s_entries[high];
    if (out_of_order(a, b, descending))
    {
        s_entries[low] = b;
        s_entries[high] = a;
    }
    GroupMemoryBarrierWithGroupSync();
}

[numthreads(PARTICLE_SORT_CHUNK / 2, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint2 chunk = u_sort_chunks[group.x];
    Emitter e = u_emitters[chunk.x];
    uint count = e.layout.z;
    uint mode = u_params.mode.x;
    uint k = u_params.mode.y;
    uint j = u_params.mode.z;
    if (mode != PARTICLE_SORT_PRESORT && k > count)
    {
        return;
    }
    uint base = e.ring.x;

    if (mode == PARTICLE_SORT_GLOBAL)
    {
        uint low = pair_low(chunk.y * (PARTICLE_SORT_CHUNK / 2u) + lane, j);
        uint high = low | j;
        uint2 a = u_entries[base + low];
        uint2 b = u_entries[base + high];
        if (out_of_order(a, b, (low & k) == 0u))
        {
            u_entries[base + low] = b;
            u_entries[base + high] = a;
        }
        return;
    }

    uint first = chunk.y * PARTICLE_SORT_CHUNK;
    s_entries[lane] = u_entries[base + first + lane];
    s_entries[lane + PARTICLE_SORT_CHUNK / 2u] = u_entries[base + first + lane + PARTICLE_SORT_CHUNK / 2u];
    GroupMemoryBarrierWithGroupSync();
    if (mode == PARTICLE_SORT_PRESORT)
    {
        for (uint size = 2u; size <= PARTICLE_SORT_CHUNK; size <<= 1)
        {
            for (uint gap = size >> 1; gap > 0u; gap >>= 1)
            {
                local_step(lane, first, size, gap);
            }
        }
    }
    else
    {
        for (uint gap = j; gap > 0u; gap >>= 1)
        {
            local_step(lane, first, k, gap);
        }
    }
    u_entries[base + first + lane] = s_entries[lane];
    u_entries[base + first + lane + PARTICLE_SORT_CHUNK / 2u] = s_entries[lane + PARTICLE_SORT_CHUNK / 2u];
}
