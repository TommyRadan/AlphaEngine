// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

#include "include/bindings.glsl"

// Reconstructs each pixel's previous-frame screen position from depth.
// The depth was rasterised with the projection offset by this frame's
// temporal-AA jitter, so the pixel's clip-space point (NDC xy from the
// UV, NDC z straight from the depth buffer, which stores it unchanged in
// [0, 1]) is first moved back by that jitter: that is the surface's
// true, unjittered position. It is then pushed through the baked
// reprojection matrix prevViewProj * inverse(curViewProj), both
// unjittered, which takes it to the previous frame's clip space
// directly; the perspective divide there yields the previous NDC and
// hence the previous UV. The motion vector is the delta between the two
// unjittered UVs, so the TAA resolve reads history at
// texCoord - velocity on the pixel grid it accumulates on: a static
// camera yields exactly zero motion whatever the jitter.
//
// Background pixels (depth at the far plane) reproject through the same
// matrix, so a panning or rotating camera still produces correct motion
// for the skybox. This is every pixel's camera motion; the velocity pass
// then draws the draws that moved on their own over it
// (object_velocity.frag.glsl). rendering_engine::reprojected_motion
// (passes/motion_vectors.hpp) is the same computation in C++.

#include "include/coordinates.glsl"

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec2 fragColor;

layout(set = 0, binding = 0) uniform texture2D sceneDepth_texture;
layout(set = 0, binding = 0 + BINDING_SAMPLER_OFFSET) uniform sampler sceneDepth_sampler;
#define sceneDepth sampler2D(sceneDepth_texture, sceneDepth_sampler)

#include "include/reprojection.glsl"

void main()
{
    float depth = texture(sceneDepth, texCoord).r;

    // Current pixel in NDC, with the raster jitter undone (clip space
    // before the divide is the same point scaled by w, which cancels in
    // the divide below).
    vec2 ndc_xy = uv_to_ndc(texCoord) - u_reproj.jitter.xy;
    vec3 ndc = vec3(ndc_xy, depth);

    vec4 prev_clip = u_reproj.reprojection * vec4(ndc, 1.0);
    vec2 prev_ndc = prev_clip.xy / prev_clip.w;

    vec2 current_uv = ndc_to_uv(ndc_xy);
    vec2 prev_uv = ndc_to_uv(prev_ndc);

    fragColor = current_uv - prev_uv;
}
