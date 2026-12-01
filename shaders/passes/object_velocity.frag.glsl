// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Fragment stage of the velocity pass's object pipelines: writes the
// motion of a moved draw's surface where that surface is what the scene
// depth holds, over the camera motion the pass wrote first
// (velocity.frag.glsl). The pass has no depth attachment, so the test is
// made here, on view-space distances with a small slack: the object
// pipelines' vertex stage is not the material's and need not place a
// vertex at bit-identical depth. A fragment behind the scene's surface is
// discarded and the pixel keeps the motion of whatever covers it.
// rendering_engine::clip_motion and object_fragment_visible
// (passes/motion_vectors.hpp) are the same computation in C++.

#include "include/bindings.glsl"
#include "include/coordinates.glsl"
#include "include/reprojection.glsl"

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;

layout(location = 0) out vec2 motion;

layout(set = 0, binding = 0) uniform texture2D sceneDepth_texture;
layout(set = 0, binding = 0 + BINDING_SAMPLER_OFFSET) uniform sampler sceneDepth_sampler;

float view_depth(float depth)
{
    vec4 view = u_reproj.inverseProjection * vec4(0.0, 0.0, depth, 1.0);
    return -view.z / view.w;
}

void main()
{
    float sceneDepth =
        texelFetch(sampler2D(sceneDepth_texture, sceneDepth_sampler), ivec2(gl_FragCoord.xy), 0).r;
    float sceneDistance = view_depth(sceneDepth);
    if (view_depth(gl_FragCoord.z) > sceneDistance * (1.0 + u_reproj.depthTolerance.x) + u_reproj.depthTolerance.y)
    {
        discard;
    }

    vec2 currentUv = ndc_to_uv(currentClip.xy / currentClip.w);
    vec2 previousUv = ndc_to_uv(previousClip.xy / previousClip.w);
    motion = currentUv - previousUv;
}
