// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Moves every particle of every playing emitter on by one frame
// (rendering_engine/particles/particle_system.hpp). One workgroup takes
// one block of 256 particles of one emitter's ring, each invocation one
// slot: the slots this frame's spawns fall on (counted from the ring's
// head) take new particles, spread over the frame, and every other live
// particle ages, is pushed by gravity, the noise flow and the attractors,
// loses velocity to drag, takes on the scene's wind by its emitter's share
// (include/wind.hlsli) and, where it falls behind the depth the last
// frame's particle pass kept, bounces off the surface there (an emitter
// that collides with the global distance field leaves that to
// passes/particle_field_collision.hlsl while it runs). A slot whose
// particle outlives its lifetime dies. Each workgroup writes its live
// count, which the CPU reads back for the frame's statistics.
//
// The kernel reads and writes buffers alone (the collision depth is a
// buffer the particle pass fills), so it runs on the async compute queue.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/particles.hlsli"
#include "include/wind.hlsli"

[[vk::binding(BINDING_PARTICLE_PARAMS, 0)]] ConstantBuffer<ParticleParams> u_params;
[[vk::binding(BINDING_PARTICLE_PARTICLES, 0)]] RWStructuredBuffer<Particle> u_particles;
[[vk::binding(BINDING_PARTICLE_EMITTERS, 0)]] StructuredBuffer<Emitter> u_emitters;
[[vk::binding(BINDING_PARTICLE_BLOCKS, 0)]] StructuredBuffer<uint2> u_blocks;
[[vk::binding(BINDING_PARTICLE_ALIVE, 0)]] RWStructuredBuffer<uint> u_alive;
[[vk::binding(BINDING_PARTICLE_COLLISION, 0)]] StructuredBuffer<float> u_collision;
[[vk::binding(BINDING_PARTICLE_CURVES, 0)]] StructuredBuffer<float4> u_curves;
[[vk::binding(BINDING_PARTICLE_WIND, 0)]] ConstantBuffer<WindBlock> u_wind;

AE_WIND_SAMPLER(wind_active, wind_at, u_wind)

groupshared uint s_alive;

// A point of the emitter's shape, in the effect's frame, and the direction
// a particle starting there moves off in.
void emission(Emitter e, uint seed, out float3 position, out float3 direction)
{
    uint shape = particle_shape(e);
    float radius = e.spinShape.z;
    bool surface = (e.info.z & PARTICLE_FLAG_SURFACE) != 0u;
    float u0 = particle_random(seed, 20u);
    float u1 = particle_random(seed, 21u);
    float u2 = particle_random(seed, 22u);
    position = float3(0.0, 0.0, 0.0);
    if (shape == PARTICLE_SHAPE_SPHERE || shape == PARTICLE_SHAPE_HEMISPHERE)
    {
        float z = u0 * 2.0 - 1.0;
        float phi = u1 * 6.28318530718;
        float ring = sqrt(saturate(1.0 - z * z));
        float3 unit = float3(ring * cos(phi), ring * sin(phi), shape == PARTICLE_SHAPE_HEMISPHERE ? abs(z) : z);
        position = unit * radius * (surface ? 1.0 : pow(u2, 1.0 / 3.0));
    }
    else if (shape == PARTICLE_SHAPE_BOX)
    {
        float3 unit = float3(u0, u1, u2) * 2.0 - 1.0;
        if (surface)
        {
            // On one of the six faces, picked by a fourth draw.
            uint face = min(uint(particle_random(seed, 23u) * 6.0), 5u);
            unit[face >> 1] = (face & 1u) != 0u ? 1.0 : -1.0;
        }
        position = unit * e.extents.xyz;
    }
    else if (shape == PARTICLE_SHAPE_DISC)
    {
        float phi = u1 * 6.28318530718;
        position = float3(cos(phi), sin(phi), 0.0) * radius * (surface ? 1.0 : sqrt(u0));
    }

    // Within the spread's cone about +Z: a uniform direction on the cap.
    float cosine = lerp(e.spinShape.w, 1.0, particle_random(seed, 24u));
    float sine = sqrt(saturate(1.0 - cosine * cosine));
    float angle = particle_random(seed, 25u) * 6.28318530718;
    direction = float3(sine * cos(angle), sine * sin(angle), cosine);
    if ((e.info.z & PARTICLE_FLAG_RADIAL) != 0u && dot(position, position) > 1e-10)
    {
        direction = normalize(position);
    }
}

// A new particle: the k-th of this frame's n spawns, born (k + 0.5) / n
// of the way through the frame, where the emitter was then. `lived` is the
// part of the frame since its birth, which the step moves it on by.
Particle spawn(Emitter e, uint k, out float lived)
{
    uint serial = e.info.x + k;
    uint seed = particle_hash(e.info.y ^ particle_hash(serial));
    float n = float(max(e.ring.w, 1u));
    float through = (float(k) + 0.5) / n;

    float3 position;
    float3 direction;
    emission(e, seed, position, direction);
    float speed = lerp(e.lifetimeSpeed.z, e.lifetimeSpeed.w, particle_random(seed, 2u));
    float3 velocity = direction * speed;
    if ((e.info.z & PARTICLE_FLAG_LOCAL) == 0u)
    {
        // A world-space particle starts where the node was when it was
        // born, between last frame's place and this frame's.
        float3 then = mul(e.previousWorld, float4(position, 1.0)).xyz;
        float3 now = mul(e.world, float4(position, 1.0)).xyz;
        position = lerp(then, now, through);
        velocity = mul((float3x3)e.world, velocity);
    }

    Particle p;
    p.positionAge = float4(position, 0.0);
    p.velocityLifetime = float4(velocity, lerp(e.lifetimeSpeed.x, e.lifetimeSpeed.y, particle_random(seed, 1u)));
    p.seed = seed;
    p.size = lerp(e.sizeRotation.x, e.sizeRotation.y, particle_random(seed, 3u));
    p.rotation = lerp(e.sizeRotation.z, e.sizeRotation.w, particle_random(seed, 4u));
    p.spin = lerp(e.spinShape.x, e.spinShape.y, particle_random(seed, 5u));
    lived = e.timing.x * (1.0 - through);
    return p;
}

// The divergence-free flow the noise force pushes along: the curl of two
// sine fields, about one unit strong, at frequency `frequency`, drifting
// with time.
float3 noise_flow(float3 position, float frequency, float drift)
{
    float3 q = position * frequency + drift * float3(0.31, 0.53, 0.79);
    float3 r = position * frequency * 1.7 + float3(1.3, 2.9, 4.1) - drift * float3(0.67, 0.43, 0.29);
    return 0.5 * float3(cos(r.y) - cos(q.z), cos(r.z) - cos(q.x), cos(r.x) - cos(q.y));
}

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
    // The rows' cross products are the inverse's columns.
    return transpose(float3x3(bc, cross(c, a), cross(a, b))) / det;
}

// The point of the collision depth at texel `texel`, in the world.
float3 collision_point(int2 texel)
{
    uint2 size = u_params.counts.zw;
    int2 clamped = clamp(texel, int2(0, 0), int2(size) - 1);
    float depth = u_collision[clamped.y * size.x + clamped.x];
    float2 uv = (float2(clamped) + 0.5) / float2(size);
    return unproject_point(u_params.collisionInverseViewProjection, uv_to_ndc(uv), depth);
}

// Bounces particle `p` (its world position and velocity) off the depth
// the collision buffer holds, where it fell behind that depth this step.
void collide(Emitter e, inout float3 position, inout float3 velocity, float radius, float step)
{
    float4 clip = mul(u_params.collisionViewProjection, float4(position, 1.0));
    if (clip.w <= 0.0)
    {
        return;
    }
    float3 ndc = clip.xyz / clip.w;
    if (any(abs(ndc.xy) > 1.0) || ndc.z <= 0.0 || ndc.z >= 1.0)
    {
        return;
    }
    uint2 size = u_params.counts.zw;
    int2 texel = int2(min(ndc_to_uv(ndc.xy) * float2(size), float2(size) - 1.0));
    float depth = u_collision[texel.y * size.x + texel.x];
    if (!depth_is_nearer(depth, ndc.z, 0.0) || depth_is_background(depth))
    {
        return;
    }
    // Behind the surface; only by about what one step moves it, so a
    // particle passing behind an object is left alone.
    float3 surface = collision_point(texel);
    float thickness = max(length(velocity) * step * 2.0, 0.1) + radius;
    if (distance(position, surface) > thickness)
    {
        return;
    }
    float3 across = collision_point(texel + int2(1, 0)) - collision_point(texel - int2(1, 0));
    float3 down = collision_point(texel + int2(0, 1)) - collision_point(texel - int2(0, 1));
    float3 normal = cross(across, down);
    if (dot(normal, normal) < 1e-12)
    {
        return;
    }
    normal = normalize(normal);
    if (dot(normal, velocity) > 0.0)
    {
        normal = -normal;
    }
    float into = dot(velocity, normal);
    float3 along = velocity - into * normal;
    velocity = along * (1.0 - e.collision.y) - into * normal * e.collision.x;
    position = surface + normal * radius;
}

[numthreads(PARTICLE_BLOCK_SIZE, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    if (lane == 0u)
    {
        s_alive = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    uint block_index = group.x;
    uint2 block = u_blocks[block_index];
    Emitter e = u_emitters[block.x];
    uint index = block.y + lane;
    uint slot = index - e.ring.x;
    uint capacity = e.ring.y;
    float dt = e.timing.x;

    Particle p = u_particles[index];
    if ((e.info.z & PARTICLE_FLAG_RESET) != 0u)
    {
        p.velocityLifetime.w = 0.0;
        p.positionAge = float4(0.0, 0.0, 0.0, 0.0);
    }
    else if ((e.info.z & PARTICLE_FLAG_LOCAL) == 0u)
    {
        // A particle in world space stays where it is in the world when
        // the render origin moves under it.
        p.positionAge.xyz -= u_params.originShift.xyz;
    }
    float step = dt;
    uint k = (slot + capacity - e.ring.z) % capacity;
    if (k < e.ring.w)
    {
        p = spawn(e, k, step);
    }

    if (particle_alive(p))
    {
        p.positionAge.w += step;
        if (p.positionAge.w >= p.velocityLifetime.w)
        {
            p.velocityLifetime.w = 0.0;
        }
        else if (step > 0.0)
        {
            bool local = (e.info.z & PARTICLE_FLAG_LOCAL) != 0u;
            float3 position = p.positionAge.xyz;
            float3 velocity = p.velocityLifetime.xyz;

            // The forces, in the frame the particle lives in: the effect's
            // for a local emitter, the world otherwise, where the gravity
            // and the attractors are the node's turned into the world.
            float3 gravity = local ? e.gravityDrag.xyz : mul((float3x3)e.world, e.gravityDrag.xyz);
            float3 acceleration = gravity;
            if (e.noise.x != 0.0)
            {
                acceleration += e.noise.x * noise_flow(position, e.noise.y, e.timing.y * e.noise.z);
            }
            uint attractors = min(uint(e.noise.w), 4u);
            for (uint a = 0u; a < attractors; ++a)
            {
                float3 target = local ? e.attractors[a].xyz : mul(e.world, float4(e.attractors[a].xyz, 1.0)).xyz;
                float3 toward = target - position;
                float dist = length(toward);
                float reach = e.attractorRadii[a];
                if (dist > 1e-4 && (reach <= 0.0 || dist < reach))
                {
                    float falloff = reach > 0.0 ? 1.0 - dist / reach : 1.0;
                    acceleration += toward / dist * e.attractors[a].w * falloff;
                }
            }
            // The wind drags the particle towards its own velocity.
            float drag = e.gravityDrag.w;
            if (e.collision.w > 0.0 && wind_active())
            {
                float3 blowing = wind_at(local ? mul(e.world, float4(position, 1.0)).xyz : position);
                if (local)
                {
                    blowing = mul(inverse_3x3((float3x3)e.world), blowing);
                }
                acceleration += e.collision.w * blowing;
                drag += e.collision.w;
            }
            velocity += acceleration * step;
            velocity /= 1.0 + drag * step;
            position += velocity * step;
            p.rotation += p.spin * step;

            // An emitter that collides with the distance field leaves it to
            // the field collision while that runs, and takes the depth
            // otherwise.
            bool field = (e.info.z & PARTICLE_FLAG_DISTANCE_FIELD_COLLISION) != 0u && u_params.originShift.w > 0.5;
            if ((e.info.z & PARTICLE_FLAG_COLLISION) != 0u && !field && u_params.counts.z != 0u)
            {
                float size = p.size * particle_curve(u_curves, e.layout.y + 1u, particle_life(p)).x;
                float radius = 0.5 * size * e.collision.z;
                if (local)
                {
                    float3 world_position = mul(e.world, float4(position, 1.0)).xyz;
                    float3 world_velocity = mul((float3x3)e.world, velocity);
                    collide(e, world_position, world_velocity, radius, step);
                    // Back into the effect's frame.
                    float3x3 to_local = inverse_3x3((float3x3)e.world);
                    float3 origin = float3(e.world[0].w, e.world[1].w, e.world[2].w);
                    position = mul(to_local, world_position - origin);
                    velocity = mul(to_local, world_velocity);
                }
                else
                {
                    collide(e, position, velocity, radius, step);
                }
            }
            p.positionAge.xyz = position;
            p.velocityLifetime.xyz = velocity;
        }
    }
    u_particles[index] = p;

    if (particle_alive(p))
    {
        InterlockedAdd(s_alive, 1u);
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0u)
    {
        u_alive[block_index] = s_alive;
    }
}
