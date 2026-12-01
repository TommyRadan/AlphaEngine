// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// The vertex stage of the custom_material_demo's "rim_scroll" material, a
// shader asset of the game's content rather than of the engine: it reads
// the view and the draw through the engine's headers, as the built-in
// materials do, and hands the fragment stage what it needs for its rim and
// its scrolling pattern.

#include "include/per_frame.glsl"
#include "include/per_draw.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 normal;

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec3 world_normal;
layout(location = 2) out vec2 tex_coord;

// The depth pre-pass runs this module in a depth-only pipeline, so the
// clip position must come out identical in both.
invariant gl_Position;

void main()
{
    vec4 world = u_draw.modelMatrix * vec4(position, 1.0);
    world_position = world.xyz;
    world_normal = mat3(u_draw.normalMatrix) * normal;
    tex_coord = uv;
    gl_Position = u_frame.viewProjectionMatrix * world;
}
