// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// Clears one tile of the local-light shadow atlas to the far depth: the
// shared fullscreen triangle (passes/post/fullscreen_triangle.hpp), with
// the viewport set over the tile, at depth 1.0 and drawn with the depth
// test passing always. The atlas keeps the tiles around it, so a render
// pass over it loads rather than clears.

layout(location = 0) in vec2 in_pos;

void main()
{
    gl_Position = vec4(in_pos, 1.0, 1.0);
}
