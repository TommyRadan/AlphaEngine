// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Depth-only stage for skinned casters, shared by the directional shadow
// pass, each face of the omni shadow pass and each tile of the local-light
// shadow atlas. The
// skinned twin of shadow.vert.glsl: the vertex is moved by the caster's
// joint palette in the draw-data group (set 1) exactly as the standard
// material's SKINNED variant moves it (include/per_draw.glsl), then placed
// by its model matrix, so the shadow matches the drawn pose.

#define SKINNED
#include "include/per_draw.glsl"

// The skinned record's position, joint indices and weights, at the
// locations the standard material's skinning variant reads them.
layout(location = 0) in vec3 position;
layout(location = 4) in uvec4 joints;
layout(location = 5) in vec4 weights;

// Pass-private: the light's view-projection at binding 0 of set 0, as in
// shadow.vert.glsl.
layout(set = 0, binding = 0, std140) uniform LightFrame
{
    mat4 lightViewProj;
} u_light;

void main()
{
    vec4 localPosition = skin_matrix(joints, weights) * vec4(position, 1.0);
    gl_Position = u_light.lightViewProj * u_draw.modelMatrix * localPosition;
}
