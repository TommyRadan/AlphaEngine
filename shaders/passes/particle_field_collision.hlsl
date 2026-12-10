// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Bounces the frame's particles off the global distance field
// (rendering_engine/particles/particle_field_collision.hpp, whose CPU twin
// the response is), after passes/particle_simulate.hlsl has moved them:
// one workgroup per block of the frame's block list, as the simulation's,
// each invocation one slot. A live particle of an emitter that collides
// with the field whose centre lies closer to a surface than its radius is
// pushed out along the field's gradient and loses the velocity the
// emitter's bounce and friction take; a point no ready level holds is
// open. The kernel reads the field's levels, which the graphics queue
// composes, so it runs there, not beside the simulation on the async
// compute queue.

#include "include/bindings.hlsli"
#include "include/global_distance_field_layout.hlsli"
#include "include/particles.hlsli"

[[vk::binding(BINDING_PARTICLE_PARAMS, 0)]] ConstantBuffer<GlobalDistanceFieldParams> u_gdf;
[[vk::binding(BINDING_PARTICLE_PARTICLES, 0)]] RWStructuredBuffer<Particle> u_particles;
[[vk::binding(BINDING_PARTICLE_EMITTERS, 0)]] StructuredBuffer<Emitter> u_emitters;
[[vk::binding(BINDING_PARTICLE_BLOCKS, 0)]] StructuredBuffer<uint2> u_blocks;
[[vk::binding(BINDING_PARTICLE_CURVES, 0)]] StructuredBuffer<float4> u_curves;
[[vk::binding(BINDING_PARTICLE_FIELD_LEVEL0, 0)]] Texture3D<float> gdf_level0;
[[vk::binding(BINDING_PARTICLE_FIELD_LEVEL1, 0)]] Texture3D<float> gdf_level1;
[[vk::binding(BINDING_PARTICLE_FIELD_LEVEL2, 0)]] Texture3D<float> gdf_level2;
[[vk::binding(BINDING_PARTICLE_FIELD_LEVEL3, 0)]] Texture3D<float> gdf_level3;

#include "include/global_distance_field.hlsli"

// The inverse of `m`, or zero where it has none.
float3x3 inverse_3x3(float3x3 m)
{
    float3 a = m[0];
    float3 b = m[1];
    float3 c = m[2];
    float3 bc = cross(b, c);
    float det = dot(a, bc);
    if (abs(det) < 1e-12)
    {
        return (float3x3)0;
    }
    return transpose(float3x3(bc, cross(c, a), cross(a, b))) / det;
}

[numthreads(PARTICLE_BLOCK_SIZE, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint2 block = u_blocks[group.x];
    Emitter e = u_emitters[block.x];
    uint wanted = PARTICLE_FLAG_COLLISION | PARTICLE_FLAG_DISTANCE_FIELD_COLLISION;
    if ((e.info.z & wanted) != wanted)
    {
        return;
    }
    uint index = block.y + lane;
    Particle p = u_particles[index];
    if (!particle_alive(p))
    {
        return;
    }

    float3 position = particle_world_position(e, p);
    float3 velocity = particle_world_velocity(e, p);
    uint level;
    float gap = global_distance(position, level);
    if (level >= GDF_LEVELS)
    {
        return;
    }
    float size = p.size * particle_curve(u_curves, e.layout.y + 1u, particle_life(p)).x;
    float radius = 0.5 * size * e.collision.z;
    float cell = u_gdf.windows[level].w;
    // rendering_engine::particle_field_reach and particle_field_response.
    float reach = max(length(velocity) * e.timing.x * 2.0, cell) + radius;
    if (gap >= radius || gap <= -reach)
    {
        return;
    }
    float3 normal = global_distance_normal(position, level);
    position += normal * (radius - gap);
    float into = dot(velocity, normal);
    if (into < 0.0)
    {
        float3 along = velocity - into * normal;
        velocity = along * (1.0 - e.collision.y) - normal * (into * e.collision.x);
    }

    if ((e.info.z & PARTICLE_FLAG_LOCAL) != 0u)
    {
        // Back into the effect's frame.
        float3x3 to_local = inverse_3x3((float3x3)e.world);
        float3 origin = float3(e.world[0].w, e.world[1].w, e.world[2].w);
        position = mul(to_local, position - origin);
        velocity = mul(to_local, velocity);
    }
    p.positionAge.xyz = position;
    p.velocityLifetime.xyz = velocity;
    u_particles[index] = p;
}
