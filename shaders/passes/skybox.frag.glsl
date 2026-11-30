// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

#include "include/bindings.glsl"

// Sample the environment cube along the unprojected view ray.

layout(location = 0) in vec3 viewDir;
layout(location = 0) out vec4 fragColor;

layout(set = 0, binding = 1) uniform textureCube skybox_texture;
layout(set = 0, binding = 1 + BINDING_SAMPLER_OFFSET) uniform sampler skybox_sampler;
#define skybox samplerCube(skybox_texture, skybox_sampler)

void main()
{
    fragColor = vec4(texture(skybox, normalize(viewDir)).rgb, 1.0);
}
