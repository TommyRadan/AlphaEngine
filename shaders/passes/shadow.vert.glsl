// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Depth-only stage shared by the directional shadow pass, each face of
// the omni shadow pass and each tile of the local-light shadow atlas: the
// caster's world position through the light's view-projection. The caster's model
// matrix comes from its record in the draw-data buffer (set 1), the one
// the scene pass reads for it.

#include "include/per_draw.glsl"

layout(location = 0) in vec3 position;

// Pass-private: the light's view-projection numbers locally from 0 in
// set 0.
layout(set = 0, binding = 0, std140) uniform LightFrame
{
    mat4 lightViewProj;
} u_light;

void main()
{
    gl_Position = u_light.lightViewProj * u_draw.modelMatrix * vec4(position, 1.0);
}
