// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The fragment output of a material that can blend through weighted blended
// order-independent transparency (McGuire and Bavoil 2013, "Weighted Blended
// Order-Independent Transparency"). Under ORDER_INDEPENDENT the output is the
// two targets the order-independent transparency pass composites over the
// scene (rendering_engine/passes/order_independent_transparency_pass.hpp):
// the colour premultiplied by the opacity and scaled by a weight that falls
// with the view depth, with the weighted opacity in alpha, which the
// accumulation target adds up, and the surface's optical depth, the negated
// logarithm of its transparency, which the optical depth target adds up, so
// that both targets blend alike and the composite takes the product of the
// transparencies as the exponential of the sum. Otherwise it is the colour
// and opacity, for the scene colour. A material's ps_main returns
// ae_fragment_output with the semantic AE_FRAGMENT_TARGET and builds it with
// ae_fragment_result:
//
//     ae_fragment_output ps_main(vertex_output input) AE_FRAGMENT_TARGET
//     {
//         ...
//         return ae_fragment_result(float4(color, alpha), input.position);
//     }
//
// rendering_engine::order_independent_weight
// (passes/order_independent_transparency.hpp) is the weight's C++ twin,
// which the unit tests check.
//
// Under AE_SURFACE_CAPTURE (a material's capture twin, which draws a
// surface card into the surface cache, rendering_engine/lighting/surface_cache.hpp)
// the output is the cache's three targets instead, which the material
// fills with ae_surface_capture_result: the albedo with 1 in alpha where a
// surface was drawn, the normal in the mesh's object space (the capture's
// view matrix takes world space to it) with the depth along the card, and
// the emission.
#ifndef AE_ORDER_INDEPENDENT_HLSLI
#define AE_ORDER_INDEPENDENT_HLSLI

#include "include/per_frame.hlsli"

#ifdef ORDER_INDEPENDENT

struct ae_fragment_output
{
    [[vk::location(0)]] float4 accumulation : SV_Target0;
    [[vk::location(1)]] float optical_depth : SV_Target1;
};

#define AE_FRAGMENT_TARGET

// The bounds of the weight's depth term: the far one keeps a distant
// surface from vanishing below the targets' half-float precision, the near
// one keeps a few bright surfaces close to the camera from overflowing it.
static const float AE_ORDER_INDEPENDENT_MIN_WEIGHT = 1e-2;
static const float AE_ORDER_INDEPENDENT_MAX_WEIGHT = 3e2;

// The least transparency a surface's optical depth stands for, so that an
// opaque surface's is finite: it leaves this fraction of what lies behind
// it.
static const float AE_ORDER_INDEPENDENT_MIN_TRANSPARENCY = 1e-4;

// The weight of a surface of opacity @p alpha at @p view_depth world units
// in front of the camera: the paper's depth term (its equation 7), which
// falls with the square of the depth near the camera and its sixth power
// far away, times the opacity, so the nearer and the more opaque of two
// overlapping surfaces dominate their blend.
float order_independent_weight(float alpha, float view_depth)
{
    float near_term = view_depth / 5.0;
    float far_term = view_depth / 200.0;
    float far_cubed = far_term * far_term * far_term;
    float depth_weight = 10.0 / (1e-5 + near_term * near_term + far_cubed * far_cubed);
    return alpha * clamp(depth_weight, AE_ORDER_INDEPENDENT_MIN_WEIGHT, AE_ORDER_INDEPENDENT_MAX_WEIGHT);
}

// The view depth of the fragment at window position @p position (its
// SV_Position), from its depth through the view's inverse projection, so a
// material needs no varying of its own for it.
float order_independent_view_depth(float4 position)
{
    float4 view = mul(u_frame.inverseProjectionMatrix, float4(0.0, 0.0, position.z, 1.0));
    return abs(view.z / view.w);
}

ae_fragment_output ae_fragment_result(float4 color, float4 position)
{
    float alpha = saturate(color.a);
    float weight = order_independent_weight(alpha, order_independent_view_depth(position));
    ae_fragment_output output;
    output.accumulation = float4(color.rgb * alpha, alpha) * weight;
    output.optical_depth = -log(max(1.0 - alpha, AE_ORDER_INDEPENDENT_MIN_TRANSPARENCY));
    return output;
}

#elif defined(AE_SURFACE_CAPTURE)

struct ae_fragment_output
{
    [[vk::location(0)]] float4 albedo : SV_Target0;
    [[vk::location(1)]] float4 normal_depth : SV_Target1;
    [[vk::location(2)]] float4 emission : SV_Target2;
};

#define AE_FRAGMENT_TARGET

ae_fragment_output ae_surface_capture_result(float3 albedo, float3 world_normal, float3 emission, float4 position)
{
    ae_fragment_output output;
    output.albedo = float4(saturate(albedo), 1.0);
    float3 object_normal = mul((float3x3)u_frame.viewMatrix, world_normal);
    float length2 = dot(object_normal, object_normal);
    object_normal = length2 > 1e-12 ? object_normal * rsqrt(length2) : world_normal;
    output.normal_depth = float4(object_normal, position.z);
    output.emission = float4(emission, 1.0);
    return output;
}

// A path that draws a colour alone (a wireframe) captures it as an
// unlit, upward-facing albedo.
ae_fragment_output ae_fragment_result(float4 color, float4 position)
{
    return ae_surface_capture_result(color.rgb, float3(0.0, 0.0, 1.0), float3(0.0, 0.0, 0.0), position);
}

#else

typedef float4 ae_fragment_output;

#define AE_FRAGMENT_TARGET : SV_Target0

ae_fragment_output ae_fragment_result(float4 color, float4 position)
{
    return color;
}

#endif // ORDER_INDEPENDENT

#endif // AE_ORDER_INDEPENDENT_HLSLI
