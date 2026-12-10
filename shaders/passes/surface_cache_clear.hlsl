// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Clears one tile of the surface cache's atlas before a card is captured
// into it (rendering_engine/lighting/surface_cache.hpp): a triangle over the
// viewport the tile is, at the far plane, its depth written with no test,
// and every target zero, so no surface reads as no albedo, no normal and no
// emission.

struct clear_output
{
    float4 position : SV_Position;
};

clear_output vs_main(uint vertex : SV_VertexID)
{
    float2 uv = float2((vertex << 1) & 2, vertex & 2);
    clear_output output;
    output.position = float4(uv * 2.0 - 1.0, 1.0, 1.0);
    return output;
}

struct clear_targets
{
    [[vk::location(0)]] float4 albedo : SV_Target0;
    [[vk::location(1)]] float4 normal_depth : SV_Target1;
    [[vk::location(2)]] float4 emission : SV_Target2;
};

clear_targets ps_main(clear_output input)
{
    clear_targets output;
    output.albedo = float4(0.0, 0.0, 0.0, 0.0);
    output.normal_depth = float4(0.0, 0.0, 0.0, 1.0);
    output.emission = float4(0.0, 0.0, 0.0, 0.0);
    return output;
}
