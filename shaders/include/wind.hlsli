// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The scene's wind as the shaders read it: the block, which
// rendering_engine::wind_block (rendering_engine/wind/wind_field.hpp)
// mirrors byte for byte, and the function that samples it. The scene's
// shaders find it in the per-frame block (include/per_frame.hlsli), the
// shadow casters in the light block (include/shadow_light.hlsli), and a
// kernel that binds neither takes the block in a constant buffer of its own.
// include/wind_field.hlsli defines the wind itself.
//
// 576 bytes:
//     0   WindGlobals globals     four float4s
//    64   WindZone    zones[8]    four float4s each
#ifndef AE_WIND_HLSLI
#define AE_WIND_HLSLI

#include "include/wind_field.hlsli"

struct WindBlock
{
    WindGlobals globals;
    WindZone zones[AE_WIND_ZONES];
};

// Defines `active()`, whether the scene has a wind, and `velocity(position)`,
// its velocity at a render-space position in metres per second (0 without
// one), over the WindBlock `block` of a constant buffer. A macro rather than
// a function of the block, which would copy every zone out of the buffer.
#define AE_WIND_SAMPLER(active, velocity, block)                                                                       \
    bool active()                                                                                                      \
    {                                                                                                                  \
        return block.globals.state.x > 0.0f;                                                                           \
    }                                                                                                                  \
    float3 velocity(float3 position)                                                                                   \
    {                                                                                                                  \
        if (block.globals.state.x <= 0.0f)                                                                             \
        {                                                                                                              \
            return float3(0.0f, 0.0f, 0.0f);                                                                           \
        }                                                                                                              \
        WindSample gathered = wind_scene(block.globals, position);                                                     \
        uint count = min(uint(block.globals.state.y), uint(AE_WIND_ZONES));                                            \
        for (uint i = 0u; i < count; ++i)                                                                              \
        {                                                                                                              \
            gathered = wind_through_zone(gathered, block.zones[i], position);                                          \
        }                                                                                                              \
        return wind_velocity(block.globals, gathered);                                                                 \
    }

#endif // AE_WIND_HLSLI
