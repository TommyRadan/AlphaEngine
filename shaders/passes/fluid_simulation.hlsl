// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The grid fluid's kernels (rendering_engine/volumes/fluid_simulation.hpp,
// fluid_simulator.hpp), one compiled per value of FLUID_KERNEL, a thread
// per cell; each is the twin of its step of the CPU's step_fluid. Velocity
// lives on the cells' faces (a cell's xyz the X, Y and Z velocity on its
// -X, -Y and -Z faces), density and heat at their centres (x and y). Every
// kernel reads textures and writes write-only storage textures of other
// ones, so no texture is read and written in one dispatch, and names the
// format each is created with, as WebGPU's storage textures require:
//   0 clear:            zero the velocity, the scalars and the pressure
//   1 sources:          velocity A, scalars A -> velocity B, scalars B
//   2 curl:             velocity B -> curl
//   3 vorticity:        velocity B, curl -> velocity A
//   4 advect velocity:  velocity A -> velocity B
//   5 divergence:       velocity B -> divergence
//   6 jacobi:           pressure, divergence -> the other pressure
//   7 project:          velocity B, pressure -> velocity A
//   8 advect scalars:   scalars B, velocity A -> scalars A

#include "include/bindings.hlsli"

#ifndef FLUID_KERNEL
#define FLUID_KERNEL 0
#endif

// std140, mirroring rendering_engine::gpu_fluid_params.
struct FluidParams
{
    float4 grid;       // xyz resolution, w cell size
    float4 origin;     // xyz the box's near corner in the node's space, w the step's seconds
    float4 forces;     // x buoyancy, y weight, z cooling, w density dissipation
    float4 flow;       // x velocity dissipation, y vorticity, z sources, w obstacles
    float4 sources[12];   // per source: centre + shape, size + density rate, velocity + temperature rate
    float4 obstacles[8];  // per obstacle: centre + shape, size
};

[[vk::binding(0, 0)]] ConstantBuffer<FluidParams> u_fluid;

static const float FLUID_JACOBI_WEIGHT = 2.0 / 3.0;

int3 grid_size()
{
    return int3(u_fluid.grid.xyz);
}

float3 local_point(float3 cellPoint)
{
    return u_fluid.origin.xyz + cellPoint * u_fluid.grid.w;
}

bool shape_contains(float shape, float3 center, float3 size, float3 p)
{
    float3 d = p - center;
    if (shape > 1.5)
    {
        return all(abs(d) <= 0.5 * size);
    }
    if (shape > 0.5)
    {
        return dot(d, d) <= size.x * size.x;
    }
    return false;
}

bool cell_solid(int3 c)
{
    if (any(c < 0) || any(c >= grid_size()))
    {
        return true;
    }
    float3 p = local_point(float3(c) + 0.5);
    for (int o = 0; o < int(u_fluid.flow.w); ++o)
    {
        if (shape_contains(u_fluid.obstacles[o * 2].w, u_fluid.obstacles[o * 2].xyz, u_fluid.obstacles[o * 2 + 1].xyz, p))
        {
            return true;
        }
    }
    return false;
}

int3 axis_step(int axis)
{
    return int3(axis == 0 ? 1 : 0, axis == 1 ? 1 : 0, axis == 2 ? 1 : 0);
}

// Whether a cell's -axis face carries no velocity: on the wall or beside a solid cell.
bool face_fixed(int axis, int3 c)
{
    return c[axis] == 0 || cell_solid(c) || cell_solid(c - axis_step(axis));
}

// Where a cell's -axis face lies in cell space.
float3 face_point(int axis, int3 c)
{
    return float3(c) + float3(axis == 0 ? 0.0 : 0.5, axis == 1 ? 0.0 : 0.5, axis == 2 ? 0.0 : 0.5);
}

#if FLUID_KERNEL == 0

[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> velocityOut;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> scalarsOut;
[[vk::binding(3, 0)]] [[vk::image_format("r32f")]] RWTexture3D<float> pressureOut;

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    if (any(int3(id) >= grid_size()))
    {
        return;
    }
    velocityOut[id] = (float4)(0.0);
    scalarsOut[id] = (float4)(0.0);
    pressureOut[id] = 0.0;
}

#elif FLUID_KERNEL == 1

[[vk::binding(1, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(2, 0)]] Texture3D<float4> scalarsIn;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> velocityOut;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> scalarsOut;

// A cell's density and heat after the step's sources.
float2 scalars_after_sources(int3 c)
{
    if (cell_solid(c))
    {
        return (float2)(0.0);
    }
    float2 scalars = scalarsIn.Load(int4(c, 0)).xy;
    float3 p = local_point(float3(c) + 0.5);
    float dt = u_fluid.origin.w;
    for (int s = 0; s < int(u_fluid.flow.z); ++s)
    {
        float4 a = u_fluid.sources[s * 3];
        float4 b = u_fluid.sources[s * 3 + 1];
        float4 v = u_fluid.sources[s * 3 + 2];
        if (shape_contains(a.w, a.xyz, b.xyz, p))
        {
            scalars += float2(b.w, v.w) * dt;
        }
    }
    return scalars;
}

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    float dt = u_fluid.origin.w;
    float2 scalars = scalars_after_sources(c);
    float3 velocity = velocityIn.Load(int4(c, 0)).xyz;
    float pull = min(1.0, 8.0 * dt);
    for (int axis = 0; axis < 3; ++axis)
    {
        float3 p = local_point(face_point(axis, c));
        for (int s = 0; s < int(u_fluid.flow.z); ++s)
        {
            float4 a = u_fluid.sources[s * 3];
            float4 b = u_fluid.sources[s * 3 + 1];
            float4 v = u_fluid.sources[s * 3 + 2];
            if (any(v.xyz != 0.0) && shape_contains(a.w, a.xyz, b.xyz, p))
            {
                velocity[axis] += (v[axis] - velocity[axis]) * pull;
            }
        }
    }
    if (c.z > 0)
    {
        float2 below = scalars_after_sources(c - int3(0, 0, 1));
        float2 mean = 0.5 * (scalars + below);
        velocity.z += dt * (u_fluid.forces.x * mean.y - u_fluid.forces.y * mean.x);
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        if (face_fixed(axis, c))
        {
            velocity[axis] = 0.0;
        }
    }
    velocityOut[id] = float4(velocity, 0.0);
    scalarsOut[id] = float4(scalars, 0.0, 0.0);
}

#elif FLUID_KERNEL == 2

[[vk::binding(1, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> curlOut;

int3 clamp_cell(int3 c)
{
    return clamp(c, (int3)(0), grid_size() - 1);
}

// The velocity at a cell's centre: the mean of its two faces on each axis.
float3 centre_velocity(int3 c)
{
    float3 velocity = velocityIn.Load(int4(c, 0)).xyz;
    float3 result;
    for (int axis = 0; axis < 3; ++axis)
    {
        int3 next = c + axis_step(axis);
        float far = next[axis] < grid_size()[axis] ? velocityIn.Load(int4(next, 0))[axis] : 0.0;
        result[axis] = 0.5 * (velocity[axis] + far);
    }
    return result;
}

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    float h = u_fluid.grid.w;
    float3 dx = (centre_velocity(clamp_cell(c + int3(1, 0, 0))) - centre_velocity(clamp_cell(c - int3(1, 0, 0)))) / (2.0 * h);
    float3 dy = (centre_velocity(clamp_cell(c + int3(0, 1, 0))) - centre_velocity(clamp_cell(c - int3(0, 1, 0)))) / (2.0 * h);
    float3 dz = (centre_velocity(clamp_cell(c + int3(0, 0, 1))) - centre_velocity(clamp_cell(c - int3(0, 0, 1)))) / (2.0 * h);
    float3 curl = float3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x);
    curlOut[id] = float4(curl, length(curl));
}

#elif FLUID_KERNEL == 3

[[vk::binding(1, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(2, 0)]] Texture3D<float4> curlIn;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> velocityOut;

int3 clamp_cell(int3 c)
{
    return clamp(c, (int3)(0), grid_size() - 1);
}

float curl_magnitude(int3 c)
{
    return curlIn.Load(int4(clamp_cell(c), 0)).w;
}

// The confinement force at a cell's centre.
float3 confinement(int3 c)
{
    float3 gradient = float3(curl_magnitude(c + int3(1, 0, 0)) - curl_magnitude(c - int3(1, 0, 0)),
                             curl_magnitude(c + int3(0, 1, 0)) - curl_magnitude(c - int3(0, 1, 0)),
                             curl_magnitude(c + int3(0, 0, 1)) - curl_magnitude(c - int3(0, 0, 1)));
    float len = length(gradient);
    if (len < 1e-6)
    {
        return (float3)(0.0);
    }
    float3 omega = curlIn.Load(int4(c, 0)).xyz;
    return cross(gradient / len, omega) * (u_fluid.flow.y * u_fluid.grid.w);
}

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    float dt = u_fluid.origin.w;
    float3 velocity = velocityIn.Load(int4(c, 0)).xyz;
    float3 here = confinement(c);
    for (int axis = 0; axis < 3; ++axis)
    {
        if (face_fixed(axis, c))
        {
            continue;
        }
        float3 below = confinement(clamp_cell(c - axis_step(axis)));
        velocity[axis] += dt * 0.5 * (here[axis] + below[axis]);
    }
    velocityOut[id] = float4(velocity, 0.0);
}

#elif FLUID_KERNEL == 4

[[vk::binding(1, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState velocityIn_sampler;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> velocityOut;

// The velocity at a point of cell space, each component from its faces.
float3 velocity_at(float3 p)
{
    float3 n = float3(grid_size());
    return float3(velocityIn.SampleLevel(velocityIn_sampler, (p + float3(0.5, 0.0, 0.0)) / n, 0.0).x,
                  velocityIn.SampleLevel(velocityIn_sampler, (p + float3(0.0, 0.5, 0.0)) / n, 0.0).y,
                  velocityIn.SampleLevel(velocityIn_sampler, (p + float3(0.0, 0.0, 0.5)) / n, 0.0).z);
}

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    float dt = u_fluid.origin.w;
    float keep = max(0.0, 1.0 - u_fluid.flow.x * dt);
    float3 result;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (face_fixed(axis, c))
        {
            result[axis] = 0.0;
            continue;
        }
        float3 p = face_point(axis, c);
        float3 back = p - velocity_at(p) * (dt / u_fluid.grid.w);
        result[axis] = velocity_at(back)[axis] * keep;
    }
    velocityOut[id] = float4(result, 0.0);
}

#elif FLUID_KERNEL == 5

[[vk::binding(1, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(2, 0)]] [[vk::image_format("r32f")]] RWTexture3D<float> divergenceOut;

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    if (cell_solid(c))
    {
        divergenceOut[id] = 0.0;
        return;
    }
    float3 near = velocityIn.Load(int4(c, 0)).xyz;
    float sum = 0.0;
    for (int axis = 0; axis < 3; ++axis)
    {
        int3 next = c + axis_step(axis);
        float far = next[axis] < grid_size()[axis] ? velocityIn.Load(int4(next, 0))[axis] : 0.0;
        sum += far - near[axis];
    }
    divergenceOut[id] = sum / u_fluid.grid.w;
}

#elif FLUID_KERNEL == 6

[[vk::binding(1, 0)]] Texture3D<float> pressureIn;
[[vk::binding(2, 0)]] Texture3D<float> divergenceIn;
[[vk::binding(3, 0)]] [[vk::image_format("r32f")]] RWTexture3D<float> pressureOut;

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    if (cell_solid(c))
    {
        pressureOut[id] = 0.0;
        return;
    }
    // The fluid neighbours' pressures; a solid one holds its face still,
    // so it leaves the sum.
    float sum = 0.0;
    float count = 0.0;
    for (int axis = 0; axis < 3; ++axis)
    {
        for (int side = -1; side <= 1; side += 2)
        {
            int3 neighbour = c + axis_step(axis) * side;
            if (!cell_solid(neighbour))
            {
                sum += pressureIn.Load(int4(neighbour, 0));
                count += 1.0;
            }
        }
    }
    float h = u_fluid.grid.w;
    float self = pressureIn.Load(int4(c, 0));
    float jacobi = count > 0.0 ? (sum - divergenceIn.Load(int4(c, 0)) * h * h) / count : 0.0;
    pressureOut[id] = self + FLUID_JACOBI_WEIGHT * (jacobi - self);
}

#elif FLUID_KERNEL == 7

[[vk::binding(1, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(2, 0)]] Texture3D<float> pressureIn;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> velocityOut;

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    float3 velocity = velocityIn.Load(int4(c, 0)).xyz;
    float here = pressureIn.Load(int4(c, 0));
    for (int axis = 0; axis < 3; ++axis)
    {
        if (face_fixed(axis, c))
        {
            velocity[axis] = 0.0;
            continue;
        }
        float below = pressureIn.Load(int4(c - axis_step(axis), 0));
        velocity[axis] -= (here - below) / u_fluid.grid.w;
    }
    velocityOut[id] = float4(velocity, 0.0);
}

#elif FLUID_KERNEL == 8

[[vk::binding(1, 0)]] Texture3D<float4> scalarsIn;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState scalarsIn_sampler;
[[vk::binding(2, 0)]] Texture3D<float4> velocityIn;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState velocityIn_sampler;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> scalarsOut;

float3 velocity_at(float3 p)
{
    float3 n = float3(grid_size());
    return float3(velocityIn.SampleLevel(velocityIn_sampler, (p + float3(0.5, 0.0, 0.0)) / n, 0.0).x,
                  velocityIn.SampleLevel(velocityIn_sampler, (p + float3(0.0, 0.5, 0.0)) / n, 0.0).y,
                  velocityIn.SampleLevel(velocityIn_sampler, (p + float3(0.0, 0.0, 0.5)) / n, 0.0).z);
}

[numthreads(4, 4, 4)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    int3 c = int3(id);
    if (any(c >= grid_size()))
    {
        return;
    }
    if (cell_solid(c))
    {
        scalarsOut[id] = (float4)(0.0);
        return;
    }
    float dt = u_fluid.origin.w;
    float3 p = float3(c) + 0.5;
    float3 back = p - velocity_at(p) * (dt / u_fluid.grid.w);
    float2 scalars = scalarsIn.SampleLevel(scalarsIn_sampler, back / float3(grid_size()), 0.0).xy;
    float keep = max(0.0, 1.0 - u_fluid.forces.w * dt);
    float cool = exp(-u_fluid.forces.z * dt);
    scalarsOut[id] = float4(scalars.x * keep, scalars.y * cool, 0.0, 0.0);
}

#endif
