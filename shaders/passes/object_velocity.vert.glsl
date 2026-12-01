// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Vertex stage of the velocity pass's object pipelines: a draw that moved
// since the previous frame, placed twice from its record in the draw-data
// buffer (set 1) — by its current model matrix (and, SKINNED, its current
// joint palette) and by its previous ones. The jittered current position
// rasterises the draw where the scene pass did; the two unjittered clip
// positions go to the fragment stage, which turns them into the motion
// vector (object_velocity.frag.glsl).

#include "include/per_draw.glsl"
#include "include/reprojection.glsl"

// The leading position of every mesh record, and for SKINNED the joint
// indices and weights of the skinned record, at the locations the standard
// material's skinning variant reads them.
layout(location = 0) in vec3 position;
#ifdef SKINNED
layout(location = 4) in uvec4 joints;
layout(location = 5) in vec4 weights;
#endif

layout(location = 0) out vec4 currentClip;
layout(location = 1) out vec4 previousClip;

void main()
{
#ifdef SKINNED
    vec4 localPosition = skin_matrix(joints, weights) * vec4(position, 1.0);
    vec4 previousLocalPosition = previous_skin_matrix(joints, weights) * vec4(position, 1.0);
#else
    vec4 localPosition = vec4(position, 1.0);
    vec4 previousLocalPosition = localPosition;
#endif
    vec4 world = u_draw.modelMatrix * localPosition;
    vec4 previousWorld = u_draw.previousModelMatrix * previousLocalPosition;

    currentClip = u_reproj.viewProjection * world;
    previousClip = u_reproj.previousViewProjection * previousWorld;
    gl_Position = u_reproj.jitteredViewProjection * world;
}
