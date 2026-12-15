// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Writes the edges of a run of indexed triangles as a line list
// (rendering_engine/wireframe_edges.hpp), for a wireframe draw on a device
// that rasterizes no polygon as lines. One invocation per triangle turns
// (a, b, c) into the lines (a, b), (b, c) and (c, a), as
// rendering_engine::triangle_edges does on the CPU.

#include "include/bindings.hlsli"

struct Params
{
    // The run's first index, counted from the start of the bound range of the
    // index buffer (rendering_engine::plan_wireframe_edges), and its whole
    // triangles.
    uint firstIndex;
    uint triangleCount;
    uint padding0;
    uint padding1;
};

[[vk::binding(BINDING_WIREFRAME_EDGE_PARAMS, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(BINDING_WIREFRAME_EDGE_TRIANGLES, 0)]] StructuredBuffer<uint> u_triangles;
[[vk::binding(BINDING_WIREFRAME_EDGE_LINES, 0)]] RWStructuredBuffer<uint> u_lines;

[numthreads(64, 1, 1)]
void cs_main(uint3 thread : SV_DispatchThreadID)
{
    uint face = thread.x;
    if (face >= u_params.triangleCount)
    {
        return;
    }
    uint corner = u_params.firstIndex + face * 3u;
    uint a = u_triangles[corner];
    uint b = u_triangles[corner + 1u];
    uint c = u_triangles[corner + 2u];
    uint edge = face * 6u;
    u_lines[edge] = a;
    u_lines[edge + 1u] = b;
    u_lines[edge + 2u] = b;
    u_lines[edge + 3u] = c;
    u_lines[edge + 4u] = c;
    u_lines[edge + 5u] = a;
}
