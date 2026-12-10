// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The stages of the shader generated from a material graph, which it
// includes after its evaluate_graph_surface (include/material_graph.hlsli):
// the lit vertex stage, and a fragment stage that evaluates the graph and
// lights the surface it wrote as the standard material lights its own,
// with the scene's environment where the instance has one bound. The
// WIREFRAME variant draws the base colour flat.
//
// The ALPHA_TEST variant cuts the surface out where its opacity falls below
// its alpha_cutoff output and draws the rest opaque, as the standard
// material's does: the test is taken before the lighting and the discard
// after it, so every derivative the lighting takes runs with the whole
// quad. With AE_SHADOW_CASTER the stages are the graph's shadow caster
// (include/material_graph_caster.hlsli): the caster placed in the light's
// view, and a fragment stage that evaluates the graph and discards below
// the cutoff, writing no colour; a transparent instance's translucent
// shadow (include/translucent_shadow.hlsli) is cast through the same
// stages, dithered by the graph's opacity with AE_SHADOW_DITHER, or written
// into the transmittance map by its base colour and opacity with
// AE_SHADOW_COLOR. The ORDER_INDEPENDENT variant writes the
// order-independent transparency targets in place of the scene colour
// (include/order_independent.hlsli).

#ifdef AE_SHADOW_CASTER

vertex_output vs_main(vertex_input input)
{
    return caster_vertex(input);
}

#ifdef AE_SHADOW_COLOR

float4 ps_main(vertex_output input) : SV_Target0
{
    ae_material_fragment(input);
    graph_surface surface = graph_default_surface(input);
    evaluate_graph_surface(input, surface);
    return translucent_shadow_texel(surface.base_color, surface.opacity, input.position);
}

#else

void ps_main(vertex_output input)
{
    ae_material_fragment(input);
    graph_surface surface = graph_default_surface(input);
    evaluate_graph_surface(input, surface);
#ifdef AE_SHADOW_DITHER
    if (surface.opacity <= translucent_shadow_dither_threshold(input.position.xy))
#else
    if (surface.opacity < surface.alpha_cutoff)
#endif
    {
        discard;
    }
}

#endif

#else

#include "include/order_independent.hlsli"

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

ae_fragment_output ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) AE_FRAGMENT_TARGET
{
    ae_material_fragment(input);
    graph_surface surface = graph_default_surface(input);
    evaluate_graph_surface(input, surface);
#ifdef ALPHA_TEST
    bool cutOut = surface.opacity < surface.alpha_cutoff;
    surface.opacity = 1.0;
#endif
#ifdef WIREFRAME
    // Edges read best flat: the base colour alone, no lighting or fog.
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return ae_fragment_result(float4(surface.base_color, surface.opacity), input.position);
#endif
#ifdef AE_SURFACE_PREPASS
    // The depth pre-pass's surface target: the shading normal and the
    // roughness alone, no lighting (include/surface_target.hlsli).
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return surface_target_texel(front_facing ? surface.normal : -surface.normal, surface.roughness);
#endif
#ifdef AE_SURFACE_CAPTURE
    // The surface cache's capture of a card: the base colour, the shading
    // normal and the emission, no lighting (include/order_independent.hlsli).
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return ae_surface_capture_result(
        surface.base_color, front_facing ? surface.normal : -surface.normal, surface.emissive, input.position);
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
    // A graph's dielectric reflects as an index of refraction of 1.5 does.
    lit.dielectric_f0 = ((float3)(0.04));
    lit.specular_weight = 1.0;
    // A graph has no clear coat.
    lit.clearcoat = 0.0;
    lit.clearcoat_roughness = 0.0;
    lit.clearcoat_normal = lit.normal;
    // Nor a sheen.
    lit.sheen_color = ((float3)(0.0));
    lit.sheen_roughness = 0.0;
    // Nor an anisotropy.
    lit.anisotropy = 0.0;
    lit.anisotropy_direction = ((float3)(0.0));
    // Nor a scattering profile.
    lit.subsurface_color = ((float3)(0.0));
    lit.subsurface_radius = 0.0;
    lit.subsurface_profile = 0.0;
    // Nor does any light pass through it.
    lit.ior = 1.5;
    lit.transmission = 0.0;
    lit.thickness = 0.0;
    lit.attenuation_color = ((float3)(1.0));
    lit.inverse_attenuation_distance = 0.0;
    lit.diffuse_transmission = 0.0;
    lit.diffuse_transmission_color = ((float3)(1.0));

    float4 environment = material_param(environment);
    float3 color = shade_lit_surface(lit, input, front_facing, environment.x > 0.5, environment.y);
#ifdef ALPHA_TEST
    if (cutOut)
    {
        discard;
    }
#endif
    return ae_fragment_result(float4(color, surface.opacity), input.position);
}

#endif
