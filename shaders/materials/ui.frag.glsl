// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

#include "include/bindings.glsl"

// UI compositing, straight onto the LDR swapchain: the texture modulated by
// the vertex colour. An image is tinted and the material's white texel
// reduces a flat quad to the colour itself. uv (0, 0) is the image's first
// row, which the y-down projection puts at the top.
//
// Built with UI_DISTANCE_FIELD, the texture is a glyph cache page of signed
// distance fields instead (one channel: 0.5 on a glyph's outline, rising
// inside it): the fragment takes the vertex colour, with the coverage of
// the outline as alpha, an edge as wide as one screen pixel wherever the
// glyph is scaled to.

layout(location = 0) in vec2 texCoord;
layout(location = 1) in vec4 tint;
layout(location = 0) out vec4 fragColor;

// Set 0 is the ui pass's UiFrame block at binding 0; the per-draw set
// carries only the texture, at a binding of its own.
layout(set = 1, binding = 1) uniform texture2D tex_texture;
layout(set = 1, binding = 1 + BINDING_SAMPLER_OFFSET) uniform sampler tex_sampler;
#define tex sampler2D(tex_texture, tex_sampler)

void main()
{
#ifdef UI_DISTANCE_FIELD
    float distance = texture(tex, texCoord).r;
    // How much the field changes across one screen pixel, so the smoothed
    // edge stays a pixel wide at any scale.
    float width = max(fwidth(distance), 1e-4) * 0.5;
    float coverage = smoothstep(0.5 - width, 0.5 + width, distance);
    fragColor = vec4(tint.rgb, tint.a * coverage);
#else
    fragColor = texture(tex, texCoord) * tint;
#endif
}
