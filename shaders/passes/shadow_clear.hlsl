// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Clears one tile of the local-light shadow atlas to the far depth: the
// shared fullscreen triangle (passes/post/fullscreen_triangle.hpp), with
// the viewport set over the tile, at depth 1.0 and drawn with the depth
// test passing always. The atlas keeps the tiles around it, so a render
// pass over it loads rather than clears.

float4 vs_main([[vk::location(0)]] float2 position : POSITION) : SV_Position
{
    return float4(position, 1.0, 1.0);
}
