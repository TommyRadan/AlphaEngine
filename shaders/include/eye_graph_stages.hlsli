// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The stages of the shader generated from an eye material graph, which it
// includes after its evaluate_eye_surface (include/eye_graph.hlsli): the
// lit vertex stage with the node's frame, and a fragment stage that works
// out the eye's geometry at the fragment, evaluates the graph with its
// iris_uv node at the point of the iris the view sees, and shades the eye
// with the colours the graph wrote (include/eye_shading.hlsli).

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

ae_fragment_output ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) AE_FRAGMENT_TARGET
{
    ae_material_fragment(input);
    eye_fragment f = eye_fragment_of(input);
    ae_eye_graph_iris_uv = 0.5 + 0.5 * f.irisPoint;
    eye_graph_surface surface = eye_graph_default_surface();
    evaluate_eye_surface(input, surface);
    return eye_shade(input,
                     front_facing,
                     f,
                     eye_iris_albedo(f, surface.iris_color, saturate(surface.pupil_size)),
                     eye_sclera_albedo(f, surface.base_color),
                     saturate(surface.roughness),
                     surface.emissive,
                     surface.occlusion);
}
