// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The editor's ground grid after the temporal-AA resolve
// (rendering_engine::debug_draw::grid_pass): a fullscreen triangle over the
// resolved HDR scene colour, blended by the grid's coverage. The view the
// pass binds is the unjittered one, so each pixel's ray, and with it every
// one-pixel grid line, lands on the same pixel frame after frame; drawn
// before the resolve it moved by the projection jitter each frame, which
// the resolve could not hold steady. The shading is the grid material's
// (include/grid.hlsli).
//
// The scene occludes the grid through its depth, sampled rather than
// tested: it is at the render resolution, which the resolved colour may
// not share, and it carries this frame's jitter, so a surface the grid
// lies on (a floor at z = 0) is up to a render texel off where the
// unjittered grid sees it. A pixel is occluded only when the scene depth
// lies nearer than the grid's by more than the grid's depth changes over
// one render texel, which keeps the grid on such a floor without letting
// it through what stands on it.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/per_frame.hlsli"
#include "include/texture_size.hlsli"
#include "include/fullscreen.hlsli"
#include "include/grid.hlsli"

[[vk::binding(0, 1)]] Texture2D sceneDepth;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 1)]] SamplerState sceneDepth_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    // The pixel's view ray through the unjittered view, as the grid
    // material casts it.
    float2 ndc = uv_to_ndc(input.texCoord);
    float3 nearPoint = unproject_point(u_frame.inverseViewProjectionMatrix, ndc, DEPTH_NEAR);
    float3 ray = unproject_ray(u_frame.inverseViewProjectionMatrix, ndc);
    // Off the plane (behind the camera or past the far plane) the pixel is
    // discarded at the end, after every derivative is taken, so its
    // neighbours' derivatives stay defined.
    float t = grid_ground_t(nearPoint, ray);
    float3 world = nearPoint + t * ray;
    float4 clip = mul(u_frame.viewProjectionMatrix, float4(world, 1.0));
    float gridDepth = clip.z / clip.w;

    // The scene's depth under the pixel, and how far the grid's depth moves
    // across one of its texels: the output pixels a render texel spans
    // (1 / fwidth of the UV is the output size) times the grid's depth
    // change per output pixel.
    int2 depthSize = texture_size(sceneDepth, 0);
    int2 texel = clamp(((int2)(input.texCoord * ((float2)(depthSize)))), ((int2)(0)), depthSize - 1);
    float sceneZ = sceneDepth.Load(int3(texel, 0)).r;
    float2 outputSize = 1.0 / max(fwidth(input.texCoord), (float2)1e-8);
    float2 texelSpan = max(outputSize / ((float2)(depthSize)), (float2)1.0);
    float tolerance = fwidth(gridDepth) * max(texelSpan.x, texelSpan.y);

    float4 shaded = grid_shade(world, u_frame.cameraPosition.xyz);
    bool ahead = t > 0.0 && depth_is_nearer(gridDepth, DEPTH_FAR, 0.0);
    if (!ahead || depth_is_nearer(sceneZ, gridDepth, tolerance) || shaded.a <= 0.001)
    {
        discard;
    }
    return shaded;
}
