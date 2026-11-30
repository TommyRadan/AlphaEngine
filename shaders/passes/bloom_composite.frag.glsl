// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

#include "include/bindings.glsl"

// Composite: scale a blurred mip by its weight and emit it. The pipeline
// blends additively (one, one) so each level accumulates on top of the
// scene already in the target.

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;

layout(set = 0, binding = 0) uniform texture2D bloomColor_texture;
layout(set = 0, binding = 0 + BINDING_SAMPLER_OFFSET) uniform sampler bloomColor_sampler;
#define bloomColor sampler2D(bloomColor_texture, bloomColor_sampler)

layout(set = 0, binding = 1, std140) uniform Composite
{
    vec4 params; // x weight, yzw unused
} u_composite;

void main()
{
    vec3 color = texture(bloomColor, texCoord).rgb;
    fragColor = vec4(color * u_composite.params.x, 1.0);
}
