// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

#include "include/bindings.glsl"

// Bright-pass: extract pixels above the threshold with a soft knee.
// params packs (threshold, knee, 2*knee, 1/(4*knee)) so the knee curve
// costs no per-pixel divides. The original colour is preserved and
// merely scaled by its contribution, so a bloomed highlight keeps its
// hue.

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;

layout(set = 0, binding = 0) uniform texture2D sceneColor_texture;
layout(set = 0, binding = 0 + BINDING_SAMPLER_OFFSET) uniform sampler sceneColor_sampler;
#define sceneColor sampler2D(sceneColor_texture, sceneColor_sampler)

layout(set = 0, binding = 1, std140) uniform Threshold
{
    vec4 params; // x threshold, y knee, z 2*knee, w 1/(4*knee)
} u_threshold;

void main()
{
    vec3 color = texture(sceneColor, texCoord).rgb;
    float brightness = max(color.r, max(color.g, color.b));

    float threshold = u_threshold.params.x;
    float knee = u_threshold.params.y;

    // Quadratic soft knee around the threshold, then the hard
    // cutoff above it; the larger of the two wins.
    float soft = clamp(brightness - threshold + knee, 0.0, u_threshold.params.z);
    soft = soft * soft * u_threshold.params.w;
    float contribution = max(soft, brightness - threshold);
    contribution /= max(brightness, 0.0001);

    fragColor = vec4(color * contribution, 1.0);
}
