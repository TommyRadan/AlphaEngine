// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The GPU particles' records (rendering_engine/particles/packed_particles.hpp,
// byte for byte, std430) and what the kernels and the draw share: the
// random draws a particle's start values come from, its colour and size
// over life, and the flags of its emitter.
#ifndef AE_PARTICLES_HLSLI
#define AE_PARTICLES_HLSLI

// One particle (gpu_particle). A lifetime of 0 is a dead particle.
struct Particle
{
    float4 positionAge;      // xyz position (world, or the effect's frame), w age
    float4 velocityLifetime; // xyz velocity, w lifetime
    uint seed;               // its random seed
    float size;              // its start size
    float rotation;          // radians
    float spin;              // radians a second
};

// One emitter of one playing effect this frame (gpu_particle_emitter).
struct Emitter
{
    float4x4 world;
    float4x4 previousWorld;
    uint4 ring;            // x first particle, y capacity, z head, w spawns
    uint4 info;            // x first spawn's index, y seed, z flags, w first block entry
    uint4 layout;          // x blocks, y colour curve row, z sorted entries, w first sort chunk
    float4 timing;         // x dt, y time, z largest size, w softness
    float4 lifetimeSpeed;  // lifetime min, max, speed min, max
    float4 sizeRotation;   // size min, max, rotation min, max
    float4 spinShape;      // spin min, max, shape radius, cos(spread)
    float4 extents;        // box half sizes, w stretch
    float4 colorMin;
    float4 colorMax;
    float4 gravityDrag;    // xyz gravity, w drag
    float4 noise;          // x strength, y frequency, z scroll, w attractor count
    float4 collision;      // x bounce, y friction, z radius scale, w wind share
    float4 flipbook;       // x columns, y rows, z fps
    float4 attractors[4];  // xyz position, w strength
    float4 attractorRadii;
    uint4 draw;            // x index count, y first index, z base vertex
};

// The kernels' block of parameters (particle_params), std140.
struct ParticleParams
{
    float4x4 collisionViewProjection;        // the collision depth's view-projection
    float4x4 collisionInverseViewProjection;
    float4x4 viewMatrix;                     // the view the cull keys its sort by
    float4 planes[6];                        // that view's frustum, inside where dot(xyz, p) + w >= 0
    uint4 counts;                            // x blocks, y emitters, z collision width, w collision height
    uint4 mode;                              // a sort step's x mode, y k, z j
    float4 originShift;                      // xyz how far render space moved since the last simulation,
                                             // w 1 while the field collision runs after it
};

#define PARTICLE_FLAG_RESET 1u
#define PARTICLE_FLAG_LOCAL 2u
#define PARTICLE_FLAG_COLLISION 4u
#define PARTICLE_FLAG_RADIAL 8u
#define PARTICLE_FLAG_SURFACE 16u
#define PARTICLE_FLAG_LIT 32u
#define PARTICLE_FLAG_SORTED 64u
#define PARTICLE_FLAG_FLIPBOOK_OVER_LIFE 128u
#define PARTICLE_FLAG_FLIPBOOK_RANDOM 256u
#define PARTICLE_FLAG_TEXTURED 512u
#define PARTICLE_FLAG_DISTANCE_FIELD_COLLISION 1024u

#define PARTICLE_SHAPE_POINT 0u
#define PARTICLE_SHAPE_SPHERE 1u
#define PARTICLE_SHAPE_HEMISPHERE 2u
#define PARTICLE_SHAPE_BOX 3u
#define PARTICLE_SHAPE_DISC 4u

#define PARTICLE_MODE_BILLBOARD 0u
#define PARTICLE_MODE_STRETCHED 1u
#define PARTICLE_MODE_MESH 2u
#define PARTICLE_MODE_RIBBON 3u

#define PARTICLE_BLOCK_SIZE 256u
#define PARTICLE_SORT_CHUNK 512u
#define PARTICLE_CURVE_SAMPLES 32u

uint particle_shape(Emitter e)
{
    return (e.info.z >> 12) & 7u;
}

uint particle_mode(Emitter e)
{
    return (e.info.z >> 16) & 3u;
}

bool particle_alive(Particle p)
{
    return p.velocityLifetime.w > 0.0;
}

// A 32-bit integer hash (Wang's, then a multiply-xorshift round), so one
// seed gives unrelated draws for each of its streams.
uint particle_hash(uint x)
{
    x = (x ^ 61u) ^ (x >> 16);
    x *= 9u;
    x = x ^ (x >> 4);
    x *= 0x27d4eb2du;
    x = x ^ (x >> 15);
    return x;
}

// Draw `stream` of the particle seeded `seed`, uniform in [0, 1).
float particle_random(uint seed, uint stream)
{
    return float(particle_hash(seed ^ (stream * 0x9E3779B9u)) >> 8) * (1.0 / 16777216.0);
}

// The particle's point of its life, 0 (born) to 1 (dead).
float particle_life(Particle p)
{
    return saturate(p.positionAge.w / max(p.velocityLifetime.w, 1e-6));
}

// Linear between the two samples of a baked curve row around `life`.
float4 particle_curve(StructuredBuffer<float4> curves, uint row, float life)
{
    float position = saturate(life) * float(PARTICLE_CURVE_SAMPLES - 1u);
    uint first = min(uint(position), PARTICLE_CURVE_SAMPLES - 2u);
    float t = position - float(first);
    uint base = row * PARTICLE_CURVE_SAMPLES;
    return lerp(curves[base + first], curves[base + first + 1u], t);
}

// The particle's position in the world.
float3 particle_world_position(Emitter e, Particle p)
{
    if ((e.info.z & PARTICLE_FLAG_LOCAL) != 0u)
    {
        return mul(e.world, float4(p.positionAge.xyz, 1.0)).xyz;
    }
    return p.positionAge.xyz;
}

// The particle's velocity in the world.
float3 particle_world_velocity(Emitter e, Particle p)
{
    if ((e.info.z & PARTICLE_FLAG_LOCAL) != 0u)
    {
        return mul((float3x3)e.world, p.velocityLifetime.xyz);
    }
    return p.velocityLifetime.xyz;
}

// The slot after `slot` in the emitter's ring, the one spawned after it.
uint particle_next_slot(Emitter e, uint slot)
{
    return slot + 1u == e.ring.y ? 0u : slot + 1u;
}

// Whether the ribbon segment from the particle at `slot` to the next one
// spawned is drawn: both alive, and the next one younger (the ring's head,
// where the oldest particle follows the newest, breaks the strip).
bool particle_ribbon_segment(Particle p, Particle next)
{
    return particle_alive(p) && particle_alive(next) && next.positionAge.w <= p.positionAge.w;
}

#endif // AE_PARTICLES_HLSLI
