// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The scene's wind at a point: its gusts, its profile over height and its
// zones. This is the one definition of them. The shaders include it through
// include/wind.hlsli and rendering_engine/wind/wind_field.cpp compiles it as
// C++, so the wind game code asks for is the wind the frame is drawn with.
//
// It is therefore written in what the two languages share: scalars, the
// members of float2, float3 and float4 with no swizzles, literals with their
// f and u suffixes, functions that return structs instead of filling out
// parameters, and AE_WIND_FUNCTION before every function (inline in C++).
// What it calls (floor, sin, cos, pow, sqrt, min, max, clamp, lerp) the C++
// side declares before it includes this file.
//
// All positions are in render space, relative to the render origin. The
// noise's offsets carry the origin and how far the pattern has moved, both
// taken in double precision on the CPU and wrapped to the noise's period, so
// the gusts keep their precision far from the world's origin and hours in.
#ifndef AE_WIND_FIELD_HLSLI
#define AE_WIND_FIELD_HLSLI

#ifdef __cplusplus
#define AE_WIND_FUNCTION inline
#else
#define AE_WIND_FUNCTION
#endif

// The zones a block holds: the nearest to the camera.
#define AE_WIND_ZONES 8

// The gust noise repeats after this many of its cells, a power of two.
#define AE_WIND_PERIOD 1024

// The height above the ground the wind's speed is given at, in metres, and
// the heights its profile runs between: it is as at the nearer one below
// and above them.
#define AE_WIND_REFERENCE_HEIGHT 10.0f
#define AE_WIND_LOWEST_HEIGHT 1.0f
#define AE_WIND_HIGHEST_HEIGHT 1000.0f

// The wind of the whole scene.
struct WindGlobals
{
    float4 direction; // xy the unit direction it blows towards, z its speed
                      // at the reference height, w its gusts' strength
    float4 offsets;   // xy the first noise octave's offset, zw the second's
    float4 shape;     // x one over the gusts' size, y how far they turn the
                      // wind (radians), z the profile's exponent, w the
                      // ground's height in render space
    float4 state;     // x 1 while the scene has a wind, y the zones in the
                      // block, z the gusts' seed, w unused
};

// A volume that scales and turns the wind: a box with rounded edges, which
// is a box at radius 0 and a sphere at extents 0.
struct WindZone
{
    float4 centerRadius;   // xyz its centre in render space, w its radius
    float4 extentsFalloff; // xyz its half extents, w one over the distance
                           // it fades out over
    float4 rotation;       // the rotation from the world into its frame, as a
                           // quaternion's x, y, z and w
    float4 effect;         // x the wind's scale in it, y its turn (radians)
};

// The wind at a point while its parts gather: its speed and how far it is
// turned from the scene's direction.
struct WindSample
{
    float speed;
    float turn;
};

// A 32-bit hash of a lattice point under `seed`.
AE_WIND_FUNCTION uint wind_hash(uint x, uint y, uint seed)
{
    uint h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

// The noise's two channels at a lattice point, each in [-1, 1].
AE_WIND_FUNCTION float2 wind_lattice(int x, int y, uint seed)
{
    uint wrap = uint(AE_WIND_PERIOD - 1);
    uint h = wind_hash(uint(x) & wrap, uint(y) & wrap, seed);
    return float2(float(h & 0xffffu) / 32767.5f - 1.0f, float(h >> 16) / 32767.5f - 1.0f);
}

// Value noise at (x, y), a cell a unit: smooth, two channels in [-1, 1]
// around 0, x the gusts' speed and y their direction.
AE_WIND_FUNCTION float2 wind_noise(float x, float y, uint seed)
{
    float cell_x = floor(x);
    float cell_y = floor(y);
    float fx = x - cell_x;
    float fy = y - cell_y;
    float u = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    float v = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
    int ix = int(cell_x);
    int iy = int(cell_y);
    float2 a = wind_lattice(ix, iy, seed);
    float2 b = wind_lattice(ix + 1, iy, seed);
    float2 c = wind_lattice(ix, iy + 1, seed);
    float2 d = wind_lattice(ix + 1, iy + 1, seed);
    return float2(lerp(lerp(a.x, b.x, u), lerp(c.x, d.x, u), v), lerp(lerp(a.y, b.y, u), lerp(c.y, d.y, u), v));
}

// The gusts at a point: two octaves of the noise, the second half the size
// and running ahead of the first, so the gusts change as they travel.
AE_WIND_FUNCTION float2 wind_gusts(WindGlobals wind, float x, float y)
{
    uint seed = uint(wind.state.z);
    float scale = wind.shape.x;
    float2 broad = wind_noise(x * scale + wind.offsets.x, y * scale + wind.offsets.y, seed);
    float2 fine = wind_noise(2.0f * x * scale + wind.offsets.z, 2.0f * y * scale + wind.offsets.w, seed + 1u);
    return float2((2.0f * broad.x + fine.x) / 3.0f, (2.0f * broad.y + fine.y) / 3.0f);
}

// The wind's speed at `height` metres above the ground over its speed at the
// reference height: the power law of the air near the ground.
AE_WIND_FUNCTION float wind_profile(float height, float exponent)
{
    float held = clamp(height, AE_WIND_LOWEST_HEIGHT, AE_WIND_HIGHEST_HEIGHT);
    return pow(held / AE_WIND_REFERENCE_HEIGHT, exponent);
}

// The scene's wind at a point, before its zones.
AE_WIND_FUNCTION WindSample wind_scene(WindGlobals wind, float3 position)
{
    float2 gust = wind_gusts(wind, position.x, position.y);
    WindSample result;
    result.speed = wind.direction.z * (1.0f + wind.direction.w * gust.x) *
                   wind_profile(position.z - wind.shape.w, wind.shape.z);
    result.turn = wind.shape.y * gust.y;
    return result;
}

// How much a zone counts at a point: 1 inside it, easing to 0 over its
// falloff.
AE_WIND_FUNCTION float wind_zone_weight(WindZone zone, float3 position)
{
    float x = position.x - zone.centerRadius.x;
    float y = position.y - zone.centerRadius.y;
    float z = position.z - zone.centerRadius.z;
    // The point in the zone's frame: v + 2 q x (q x v + w v).
    float4 q = zone.rotation;
    float tx = 2.0f * (q.y * z - q.z * y);
    float ty = 2.0f * (q.z * x - q.x * z);
    float tz = 2.0f * (q.x * y - q.y * x);
    float local_x = x + q.w * tx + (q.y * tz - q.z * ty);
    float local_y = y + q.w * ty + (q.z * tx - q.x * tz);
    float local_z = z + q.w * tz + (q.x * ty - q.y * tx);
    float out_x = max(abs(local_x) - zone.extentsFalloff.x, 0.0f);
    float out_y = max(abs(local_y) - zone.extentsFalloff.y, 0.0f);
    float out_z = max(abs(local_z) - zone.extentsFalloff.z, 0.0f);
    float outside = max(sqrt(out_x * out_x + out_y * out_y + out_z * out_z) - zone.centerRadius.w, 0.0f);
    float inward = 1.0f - min(outside * zone.extentsFalloff.w, 1.0f);
    return inward * inward * (3.0f - 2.0f * inward);
}

// `wind` with a zone's effect at a point: scales multiply and turns add, so
// zones that overlap give the same wind in any order.
AE_WIND_FUNCTION WindSample wind_through_zone(WindSample wind, WindZone zone, float3 position)
{
    float weight = wind_zone_weight(zone, position);
    WindSample result;
    result.speed = wind.speed * lerp(1.0f, zone.effect.x, weight);
    result.turn = wind.turn + zone.effect.y * weight;
    return result;
}

// The velocity of a gathered sample, in metres per second: the scene's
// direction turned about the up axis, at the sample's speed.
AE_WIND_FUNCTION float3 wind_velocity(WindGlobals wind, WindSample gathered)
{
    float cosine = cos(gathered.turn);
    float sine = sin(gathered.turn);
    return float3((wind.direction.x * cosine - wind.direction.y * sine) * gathered.speed,
                  (wind.direction.x * sine + wind.direction.y * cosine) * gathered.speed,
                  0.0f);
}

#endif // AE_WIND_FIELD_HLSLI
