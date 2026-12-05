// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The stages of the shader generated from a material graph, which it
// includes after its evaluate_graph_surface (include/material_graph.hlsli):
// the lit vertex stage, and a fragment stage that evaluates the graph and
// lights the surface it wrote as the standard material lights its own,
// with the scene's environment where the instance has one bound. The
// WIREFRAME variant draws the base colour flat. A graph has no alpha test.

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

float4 ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) : SV_Target0
{
    ae_material_fragment(input);
    graph_surface surface = graph_default_surface(input);
    evaluate_graph_surface(input, surface);
#ifdef WIREFRAME
    // Edges read best flat: the base colour alone, no lighting or fog.
    return float4(surface.base_color, surface.opacity);
#endif

    lit_surface lit;
    lit.albedo = surface.base_color;
    lit.metalness = surface.metalness;
    lit.roughness = surface.roughness;
    lit.occlusion = surface.occlusion;
    // Only a double-sided material (no culling) draws back faces: they
    // shade as the other side of the surface, with the normal reversed.
    lit.normal = front_facing ? surface.normal : -surface.normal;
    lit.emissive = surface.emissive;

    float4 environment = material_param(environment);
    float3 color = shade_lit_surface(lit, input, front_facing, environment.x > 0.5, environment.y);
    return float4(color, surface.opacity);
}
