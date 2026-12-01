// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Depth-only stage shared by the directional shadow pass and each tile of
// the local-light shadow atlas: the caster's world position through the
// light's view-projection. The caster's model matrix comes from its
// record in the draw-data buffer (group 1), the one the scene pass reads
// for it.

#include "include/per_draw.hlsli"

// Pass-private: the light's view-projection numbers locally from 0 in
// group 0.
struct LightFrame
{
    float4x4 lightViewProj;
};

[[vk::binding(0, 0)]] ConstantBuffer<LightFrame> u_light;

float4 vs_main([[vk::location(0)]] float3 position : POSITION, uint instance : SV_InstanceID) : SV_Position
{
    DrawData draw = draw_record(instance);
    return mul(mul(u_light.lightViewProj, draw.modelMatrix), float4(position, 1.0));
}
