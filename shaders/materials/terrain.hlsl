// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The terrain material (rendering_engine/terrain/terrain_material.hpp):
// four layers, each an albedo texture tiled every layer_scale metres
// across the terrain and tinted by its layer_color, blended by the weights
// of the splat map's four channels, with a roughness per layer, lit as the
// standard material lights its surfaces through include/material_graph.hlsli.
//
// With VIRTUAL_ALBEDO a virtual texture spread once across the terrain
// (include/virtual_texture.hlsli) gives the albedo in place of the layers'
// blend; the layers' roughness stays. Its page table is bound in the first
// layer's slot and its atlas in the second's, which it does not sample.
//
// A splat map texel whose four weights are all 0 is a hole
// (assets/terrain.hpp): its opacity is 0, so the alpha-tested variant
// (ALPHA_TEST) and the shadow caster (AE_SHADOW_CASTER) cut it out, and
// every other texel is opaque. The caster reads the splat map alone.

#include "include/material_graph.hlsli"
#ifdef VIRTUAL_ALBEDO
#include "include/virtual_texture.hlsli"
#endif

void evaluate_graph_surface(vertex_output input, inout graph_surface surface)
{
    float4 weights = material_texture_2d(splat_map).Sample(material_sampler(splat_map), input.texCoord);
    float total = weights.x + weights.y + weights.z + weights.w;
    surface.opacity = total >= 0.5 ? 1.0 : 0.0;
#ifndef AE_SHADOW_CASTER
    weights /= max(total, 1e-4);
    // The point's texture coordinate in the whole terrain's texture space: a
    // tile of a terrain cut into tiles places its own in it.
    float4 placement = material_param(terrain);
    float2 whole = placement.yz + input.texCoord * placement.w;
#ifdef VIRTUAL_ALBEDO
    surface.base_color = sample_virtual_texture(material_texture_2d(layer_albedo0),
                                                material_texture_2d(layer_albedo1),
                                                material_sampler(layer_albedo1),
                                                whole,
                                                material_param(virtual_albedo_layout),
                                                material_param(virtual_albedo_pages),
                                                0.0)
                             .rgb;
#else
    // The point's distance from the whole terrain's -X, +Y corner, in metres,
    // by which every layer tiles.
    float2 metres = whole * placement.x;
    float4 scale = max(material_param(layer_scale), (float4)(1e-3));
    float3 layer0 = material_texture_2d(layer_albedo0).Sample(material_sampler(layer_albedo0), metres / scale.x).rgb;
    float3 layer1 = material_texture_2d(layer_albedo1).Sample(material_sampler(layer_albedo1), metres / scale.y).rgb;
    float3 layer2 = material_texture_2d(layer_albedo2).Sample(material_sampler(layer_albedo2), metres / scale.z).rgb;
    float3 layer3 = material_texture_2d(layer_albedo3).Sample(material_sampler(layer_albedo3), metres / scale.w).rgb;
    surface.base_color = weights.x * layer0 * material_param(layer_color0).rgb +
                         weights.y * layer1 * material_param(layer_color1).rgb +
                         weights.z * layer2 * material_param(layer_color2).rgb +
                         weights.w * layer3 * material_param(layer_color3).rgb;
#endif
    surface.roughness = saturate(dot(weights, material_param(layer_roughness)));
#endif
}

#include "include/material_graph_stages.hlsli"
