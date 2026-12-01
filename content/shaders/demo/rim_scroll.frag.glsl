// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// The fragment stage of the "rim_scroll" material: a base colour, times a
// pattern texture whose coordinates scroll with time while the SCROLL
// keyword is set, plus a Fresnel-style rim that brightens the silhouette.
// The parameters, the texture slot and the keywords are the ones the game
// module declares; this file reads them through include/per_material.glsl.
//
//   parameters  base_color (vec4), rim_color (vec4), rim_power (float),
//               scroll_speed (vec2, texture repeats per second)
//   texture     pattern (2D), which sets USE_PATTERN while bound
//   keywords    USE_PATTERN, SCROLL

#include "include/per_frame.glsl"
#include "include/per_material.glsl"

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec3 world_normal;
layout(location = 2) in vec2 tex_coord;

layout(location = 0) out vec4 frag_color;

void main()
{
    vec3 n = normalize(world_normal);
    vec3 v = normalize(u_frame.cameraPosition.xyz - world_position);

    vec3 albedo = material_param(base_color).rgb;
#ifdef USE_PATTERN
    vec2 uv = tex_coord;
#ifdef SCROLL
    uv += material_param(scroll_speed) * u_frame.time.x;
#endif
    albedo *= texture(material_texture_2d(pattern), uv).rgb;
#endif

    float facing = clamp(dot(n, v), 0.0, 1.0);
    float rim = pow(1.0 - facing, max(material_param(rim_power), 0.01));
    vec3 color = albedo * (0.35 + 0.65 * facing) + material_param(rim_color).rgb * rim;
    frag_color = vec4(color, 1.0);
}
