// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Fragment stage of the alpha-tested caster pipeline: discards where an
// ALPHA_TEST standard material's surface alpha falls below its cutoff, so
// the shadow map holds the same cut-out the scene pass draws. The depth
// itself comes from the rasteriser; there is no colour attachment.
//
// Set 2 is the caster's own standard-material group, bound as it is for
// the scene pass (set 1 is the draw-data group); only the parameter block and
// the albedo map are read. The albedo map is sampled unconditionally: an
// unbound slot holds the device's opaque white placeholder, which leaves
// the alpha unchanged.

#include "include/bindings.glsl"

layout(location = 0) in vec2 texCoord;

// The leading rows of standard.frag.glsl's Material block (std140,
// standard_material::material_ubo_size).
layout(set = 2, binding = BINDING_MATERIAL_PARAMS, std140) uniform Material
{
    vec4 baseColor;
    vec4 emissive;
    vec4 params;    // z opacity
    vec4 iblParams; // z alpha cutoff
} u_material;

layout(set = 2, binding = BINDING_MATERIAL_ALBEDO_MAP) uniform sampler2D albedoMap;

void main()
{
    float alpha = u_material.baseColor.a * u_material.params.z * texture(albedoMap, texCoord).a;
    if (alpha < u_material.iblParams.z)
    {
        discard;
    }
}
