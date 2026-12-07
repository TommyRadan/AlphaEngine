// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Culls the particles of one view (rendering_engine/particles/particle_system.hpp),
// a workgroup per block of 256 particles, an invocation per slot. A
// particle is drawn when it is alive and its sphere (its size at the
// largest the emitter's size curve takes it, or for a ribbon the segment
// to the particle spawned after it) is inside the view's frustum.
//
// Built twice. Without PARTICLE_SCATTER it writes each block's count of
// drawn particles, which particle_scan.hlsl turns into each block's offset
// in its emitter's entries. With it, it writes each drawn particle's entry
// there, in slot order: its index in the particle buffer and, for a sorted
// emitter, the key the sort orders by (its view depth's bits, which order
// as the depths do since every drawn particle is in front of the camera).
// A sorted emitter's particles that are not drawn fill the entries past
// the drawn ones with key 0, so the sort, ordering by descending key,
// leaves them at the end.

#include "include/bindings.hlsli"
#include "include/particles.hlsli"

[[vk::binding(BINDING_PARTICLE_PARAMS, 0)]] ConstantBuffer<ParticleParams> u_params;
[[vk::binding(BINDING_PARTICLE_PARTICLES, 0)]] StructuredBuffer<Particle> u_particles;
[[vk::binding(BINDING_PARTICLE_EMITTERS, 0)]] StructuredBuffer<Emitter> u_emitters;
[[vk::binding(BINDING_PARTICLE_BLOCKS, 0)]] StructuredBuffer<uint2> u_blocks;
#if defined(PARTICLE_SCATTER)
[[vk::binding(BINDING_PARTICLE_BLOCK_OFFSETS, 0)]] StructuredBuffer<uint> u_block_offsets;
[[vk::binding(BINDING_PARTICLE_ENTRIES, 0)]] RWStructuredBuffer<uint2> u_entries;
[[vk::binding(BINDING_PARTICLE_ARGS, 0)]] StructuredBuffer<uint> u_args;
#else
[[vk::binding(BINDING_PARTICLE_BLOCK_COUNTS, 0)]] RWStructuredBuffer<uint> u_block_counts;
#endif

groupshared uint s_scan[PARTICLE_BLOCK_SIZE];

bool in_frustum(float3 centre, float radius)
{
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = u_params.planes[i];
        if (dot(plane.xyz, centre) + plane.w < -radius)
        {
            return false;
        }
    }
    return true;
}

[numthreads(PARTICLE_BLOCK_SIZE, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint block_index = group.x;
    uint2 block = u_blocks[block_index];
    Emitter e = u_emitters[block.x];
    uint index = block.y + lane;
    uint slot = index - e.ring.x;
    Particle p = u_particles[index];

    bool drawn = particle_alive(p);
    float3 centre = particle_world_position(e, p);
    float radius = e.timing.z * 0.5;
    if (drawn && particle_mode(e) == PARTICLE_MODE_RIBBON)
    {
        Particle next = u_particles[e.ring.x + particle_next_slot(e, slot)];
        drawn = particle_ribbon_segment(p, next);
        float3 other = particle_world_position(e, next);
        radius += 0.5 * distance(centre, other);
        centre = 0.5 * (centre + other);
    }
    else if (particle_mode(e) == PARTICLE_MODE_STRETCHED)
    {
        // Stretched along its velocity by up to `stretch` seconds of it.
        radius += 0.5 * length(particle_world_velocity(e, p)) * e.extents.w;
    }
    drawn = drawn && in_frustum(centre, radius);

    // An exclusive scan of the block's drawn flags numbers the drawn ones.
    s_scan[lane] = drawn ? 1u : 0u;
    GroupMemoryBarrierWithGroupSync();
    for (uint offset = 1u; offset < PARTICLE_BLOCK_SIZE; offset <<= 1)
    {
        uint value = lane >= offset ? s_scan[lane - offset] : 0u;
        GroupMemoryBarrierWithGroupSync();
        s_scan[lane] += value;
        GroupMemoryBarrierWithGroupSync();
    }
    uint inclusive = s_scan[lane];

#if defined(PARTICLE_SCATTER)
    uint before = u_block_offsets[block_index] + inclusive - (drawn ? 1u : 0u);
    if (drawn)
    {
        uint key = 0u;
        if ((e.info.z & PARTICLE_FLAG_SORTED) != 0u)
        {
            float depth = -mul(u_params.viewMatrix, float4(centre, 1.0)).z;
            key = asuint(max(depth, 1e-6));
        }
        u_entries[e.ring.x + before] = uint2(key, index);
    }
    else if ((e.info.z & PARTICLE_FLAG_SORTED) != 0u)
    {
        // After every drawn entry: the drawn count, then the slots before
        // this one that are not drawn.
        uint total = u_args[block.x * 5u + 1u];
        u_entries[e.ring.x + total + (slot - before)] = uint2(0u, index);
    }
#else
    if (lane == PARTICLE_BLOCK_SIZE - 1u)
    {
        u_block_counts[block_index] = inclusive;
    }
#endif
}
