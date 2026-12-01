// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Shared vertex stage of every fullscreen-triangle pass (the post chain
// and the skybox). Three clip-space vertices, (-1,-1), (3,-1), (-1,3),
// arrive through the attribute in fullscreen_triangle.hpp; the
// triangle's slice inside the [-1, 1] viewport is the full quad, so the
// fragment stage sees every pixel exactly once. UVs are emitted in
// [0, 1] with the origin at the top left, the texture coordinate of the
// same point of every target (include/coordinates.hlsli).

#include "include/coordinates.hlsli"
#include "include/fullscreen.hlsli"

fullscreen_varyings vs_main([[vk::location(0)]] float2 position : POSITION)
{
    fullscreen_varyings output;
    output.texCoord = ndc_to_uv(position);
    output.position = float4(position, 0.0, 1.0);
    return output;
}
