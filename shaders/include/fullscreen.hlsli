// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the shared fullscreen-triangle vertex stage (passes/fullscreen.hlsl)
// hands every fullscreen pass's fragment stage: the pixel's position
// (SV_Position, in pixels from the target's top-left corner, at the pixel's
// centre) and its texture coordinate, [0, 1] with the origin at the top
// left (include/coordinates.hlsli).
#ifndef AE_FULLSCREEN_HLSLI
#define AE_FULLSCREEN_HLSLI

struct fullscreen_varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 texCoord : TEXCOORD0;
};

#endif // AE_FULLSCREEN_HLSLI
