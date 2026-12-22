// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The light block every pipeline of the shadow passes reads at binding 0 of
// group 0 (rendering_engine::shadow_light_block,
// rendering_engine/passes/shadow_casters.hpp): each cascade of the
// directional shadow pass and each tile of the local-light shadow atlas
// uploads its own and binds it by offset. Beside the light's
// view-projection it carries the camera's position, the clock and the
// scene's wind, which a material graph's caster stages read where its graph
// does (include/material_graph_caster.hlsli).
#ifndef AE_SHADOW_LIGHT_HLSLI
#define AE_SHADOW_LIGHT_HLSLI

#include "include/wind.hlsli"

struct LightFrame
{
    // The cascade's or the tile's view-projection.
    float4x4 lightViewProj;
    // xyz the world position of the camera the view renders with, w = 1.
    float4 cameraPosition;
    // x seconds since the start, y this frame's delta, as u_frame.time.
    float4 time;
    // The scene's wind, as u_frame.wind.
    WindBlock wind;
};

[[vk::binding(0, 0)]] ConstantBuffer<LightFrame> u_light;

#endif // AE_SHADOW_LIGHT_HLSLI
