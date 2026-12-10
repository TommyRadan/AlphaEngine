// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// What the shader generated from an eye material graph (a graph whose
// shading_model is "eye", assets/material_graph.hpp) is built on: the
// frame a surface graph is built on (include/material_graph.hlsli) with
// the node's frame handed to the fragment stage, the clear coat and the
// scattering on, and the eye shading model (include/eye_shading.hlsli).
// A generated shader includes this file, defines
//   void evaluate_eye_surface(vertex_output input, inout eye_graph_surface surface)
// which writes the outputs the graph drives over the defaults
// eye_graph_default_surface sets, and then includes
// include/eye_graph_stages.hlsli for its stages.
#ifndef AE_EYE_GRAPH_HLSLI
#define AE_EYE_GRAPH_HLSLI

#define AE_OBJECT_FRAME
#ifndef USE_CLEARCOAT
#define USE_CLEARCOAT
#endif
#ifndef USE_SUBSURFACE
#define USE_SUBSURFACE
#endif

#include "include/material_graph.hlsli"
#include "include/eye_shading.hlsli"

// The surface an eye graph's outputs write.
struct eye_graph_surface
{
    // The sclera's colour and perceptual roughness.
    float3 base_color;
    float roughness;
    float3 emissive;
    // Ambient occlusion: 0 hides the environment, 1 leaves it.
    float occlusion;
    // The iris's colour and the pupil's radius, a share of the iris's.
    float3 iris_color;
    float pupil_size;
};

// The surface of an eye graph that drives none of its outputs: the look's.
eye_graph_surface eye_graph_default_surface()
{
    float4 iris = material_param(iris);
    float4 sclera = material_param(sclera);
    eye_graph_surface surface;
    surface.base_color = sclera.rgb;
    surface.roughness = sclera.a;
    surface.emissive = ((float3)(0.0));
    surface.occlusion = 1.0;
    surface.iris_color = iris.rgb;
    surface.pupil_size = iris.a;
    return surface;
}

// The point of the iris the fragment's bent view ray meets, [0, 1] across
// the iris with its centre at 0.5: the iris_uv node. The stages set it
// before they evaluate the graph.
static float2 ae_eye_graph_iris_uv = float2(0.5, 0.5);

float2 eye_graph_iris_uv()
{
    return ae_eye_graph_iris_uv;
}

#endif // AE_EYE_GRAPH_HLSLI
