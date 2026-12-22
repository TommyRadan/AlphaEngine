// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the shader generated from a material graph (assets/material_graph.hpp)
// is built on: its declarations (include/per_material.hlsli), the lit
// vertex stage and lighting the standard material runs
// (include/lit_vertex.hlsli, include/lit_shading.hlsli) and the surface the
// graph writes. A generated shader includes this file, defines
//   void evaluate_graph_surface(vertex_output input, inout graph_surface surface)
// which writes the outputs the graph drives over the defaults
// graph_default_surface sets, and then includes
// include/material_graph_stages.hlsli for its stages.
//
// The scene's environment comes in declarations the generator adds to
// every graph's own and the material library binds on each instance: the
// float4 parameter environment (x set while one is bound, y the intensity
// of its ambient) and the texture slots environment_irradiance,
// environment_prefiltered and environment_brdf.
//
// Compiled with AE_SHADOW_CASTER, the same source makes the graph's shadow
// caster: include/material_graph_caster.hlsli stands in for the lit vertex
// stage and lighting, and the stages place the caster in the light's view
// and discard where the graph's opacity falls below its cutoff.
#ifndef AE_MATERIAL_GRAPH_HLSLI
#define AE_MATERIAL_GRAPH_HLSLI

#include "include/per_material.hlsli"

#ifdef AE_SHADOW_CASTER
#include "include/material_graph_caster.hlsli"
#else
#include "include/lit_vertex.hlsli"

#define irradianceMap material_texture_cube(environment_irradiance)
#define irradianceMap_sampler material_sampler(environment_irradiance)
#define prefilteredMap material_texture_cube(environment_prefiltered)
#define prefilteredMap_sampler material_sampler(environment_prefiltered)
#define brdfLut material_texture_2d(environment_brdf)
#define brdfLut_sampler material_sampler(environment_brdf)

#include "include/lit_shading.hlsli"
#include "include/surface_target.hlsli"
#endif

// The surface a graph's outputs write.
struct graph_surface
{
    float3 base_color;
    float opacity;
    float metalness;
    // Perceptual roughness.
    float roughness;
    // The unit world-space normal; back faces shade with it reversed.
    float3 normal;
    float3 emissive;
    // Ambient occlusion: 0 hides the environment, 1 leaves it.
    float occlusion;
    // The opacity below which an alpha-tested variant (ALPHA_TEST) cuts the
    // fragment out.
    float alpha_cutoff;
};

// The surface of a graph that drives none of its outputs.
graph_surface graph_default_surface(vertex_output input)
{
    graph_surface surface;
    surface.base_color = ((float3)(1.0));
    surface.opacity = 1.0;
    surface.metalness = 0.0;
    surface.roughness = 1.0;
    surface.normal = normalize(input.worldNormal);
    surface.emissive = ((float3)(0.0));
    surface.occlusion = 1.0;
    surface.alpha_cutoff = 0.5;
    return surface;
}

// Seconds since the start: the time node. The shadow caster reads the
// clock from its light block, which the shadow passes fill from the frame's.
float graph_time()
{
#ifdef AE_SHADOW_CASTER
    return u_light.time.x;
#else
    return u_frame.time.x;
#endif
}

// Whether the scene has a wind, and its velocity at a world position in
// metres per second (include/wind.hlsli). The shadow caster reads it from
// its light block, so a shadow sways with what casts it.
#ifdef AE_SHADOW_CASTER
AE_WIND_SAMPLER(graph_wind_active, graph_wind, u_light.wind)
#else
AE_WIND_SAMPLER(graph_wind_active, graph_wind, u_frame.wind)
#endif

// The world normal the tangent-space normal tangentNormal (in [-1, 1])
// stands for: the normal_map node. A variant without tangents
// (HAS_TANGENTS) has no frame to turn it by, and keeps the unit
// interpolated normal, as the standard material does; so does the shadow
// caster, which has no tangent frame.
float3 graph_normal_map(vertex_output input, float3 tangentNormal)
{
    float3 N = normalize(input.worldNormal);
#if defined(HAS_TANGENTS) && !defined(AE_SHADOW_CASTER)
    N = perturb_normal(N, input.worldTangent, tangentNormal);
#endif
    return N;
}

// An instanced draw's tint (INSTANCED), else white: the instance_tint node.
float4 graph_instance_tint(vertex_output input)
{
#if defined(INSTANCED) && !defined(AE_SHADOW_CASTER)
    return input.tint;
#else
    return ((float4)(1.0));
#endif
}

#endif // AE_MATERIAL_GRAPH_HLSLI
