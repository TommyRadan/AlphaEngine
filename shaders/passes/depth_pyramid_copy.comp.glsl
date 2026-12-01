// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Copies the scene depth into the first level of the depth pyramid (see
// rendering_engine::depth_pyramid), one invocation per texel.

#include "include/bindings.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = BINDING_DEPTH_PYRAMID_SOURCE) uniform texture2D sourceTexture;
layout(set = 0, binding = BINDING_DEPTH_PYRAMID_SOURCE + BINDING_SAMPLER_OFFSET) uniform sampler sourceSampler;
layout(set = 0, binding = BINDING_DEPTH_PYRAMID_TARGET, r32f) uniform writeonly image2D target;

void main()
{
    ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(texel, imageSize(target))))
    {
        return;
    }
    imageStore(target, texel, vec4(texelFetch(sampler2D(sourceTexture, sourceSampler), texel, 0).r));
}
