// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Vertex stage of the alpha-tested caster pipeline the directional, omni
// and local-light shadow passes share: shadow.vert.glsl's transform, plus the
// texture coordinate shadow_alpha.frag.glsl samples the caster's albedo
// alpha at. The caster's model matrix comes from its record in the
// draw-data buffer (set 1), the one the scene pass reads for it.

#include "include/per_draw.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;

layout(location = 0) out vec2 texCoord;

// Pass-private: the light's view-projection numbers locally from 0 in
// set 0.
layout(set = 0, binding = 0, std140) uniform LightFrame
{
    mat4 lightViewProj;
} u_light;

void main()
{
    texCoord = uv;
    gl_Position = u_light.lightViewProj * u_draw.modelMatrix * vec4(position, 1.0);
}
