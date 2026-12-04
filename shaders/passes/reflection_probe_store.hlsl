// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Reflection probe capture, stage 1 (rendering_engine::reflection_probe_atlas):
// one face of the capture cube from the scene a capture view rendered for
// it. Each texel of the face looks along its cube direction (dir_for_face,
// the orientation a TextureCube is sampled with); the direction, projected
// through the view-projection the face was rendered with, lands on the
// point of the rendered image that saw it, which is copied, so the face is
// right whatever way up the view was rendered.

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/ibl_common.hlsli"

struct StoreParams
{
    float4x4 viewProjection; // the capture view's, unjittered
    uint4 face;              // x the cube face written
};

[[vk::binding(0, 0)]] ConstantBuffer<StoreParams> u_store;
[[vk::binding(1, 0)]] Texture2D sceneColor;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState sceneColor_sampler;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> cube;

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    uint layers;
    cube.GetDimensions(width, height, layers);
    if (dispatch_id.x >= width || dispatch_id.y >= height)
    {
        return;
    }
    uint face = u_store.face.x;
    float2 uv = (float2(dispatch_id.xy) + 0.5) / float2(width, height);
    float3 direction = dir_for_face(int(face), uv);
    // A direction (w 0) ignores the view's translation: the face sees what
    // lies along it from the probe.
    float4 clip = mul(u_store.viewProjection, float4(direction, 0.0));
    float2 sceneUv = ndc_to_uv(clip.xy / max(clip.w, 1e-6));
    float3 radiance = sceneColor.SampleLevel(sceneColor_sampler, saturate(sceneUv), 0.0).rgb;
    cube[uint3(dispatch_id.xy, face)] = float4(radiance, 1.0);
}
