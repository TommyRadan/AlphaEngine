// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The GPU culling kernels' shared declarations (see
// rendering_engine::gpu_culling, passes/gpu_culling.hpp): the views a
// dispatch tests against, the members and batches of the pass's cull plan
// (passes/cull_plan.hpp), the mesh arena's clusters, each member's and each
// record slot's verdict, the indirect records the compaction writes, and
// the frustum and occlusion tests the kernels share.

#ifndef AE_GPU_CULL_HLSLI
#define AE_GPU_CULL_HLSLI

#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"

// Must match rendering_engine::max_cull_views.
#define MAX_CULL_VIEWS 48

// flags.x: the phase (0 a single phase, 1 the first of two, 2 the second);
// flags.y: whether the dispatch tests the depth pyramid (in the first phase,
// the previous frame's, through previousViewProjection); flags.z and w, as
// the bits of floats: the pixels a world length covers per unit of distance
// from eye.xyz (negated: at any distance, an orthographic view), and the most
// pixels a cluster's level-of-detail error may cover
// (rendering_engine::cull_eye). eye.w: how a
// cluster's backface cone is tested, 0 not at all, 1 from the eye at
// eye.xyz, 2 along the view direction eye.xyz (an orthographic view).
struct CullView
{
    float4x4 viewProjection;
    float4 planes[6];
    uint4 flags;
    float4 eye;
};

// A CullView as the uniform buffer holds it, with the view-projection's
// columns as vectors: the same bytes as a column-major float4x4. Tint's
// translation of the SPIR-V to WGSL (the WebGPU backend) fails on this
// buffer with a matrix in it.
struct CullViewData
{
    float4 viewProjectionColumns[4];
    float4 planes[6];
    uint4 flags;
    float4 eye;
};

// counts.x: the member count; counts.y: the batch count; counts.z: the
// workgroups along x of a dispatch of one workgroup per batch or member, a
// row of them; counts.w: the record slot count. pyramid.x: the depth
// pyramid's level count (0 for none); pyramid.zw: its first level's size,
// the scene depth's. previousViewProjection: the view-projection of the
// frame the pyramid was built in, which a first phase tests it through.
struct CullViews
{
    CullViewData views[MAX_CULL_VIEWS];
    uint4 counts;
    uint4 pyramid;
    // previousViewProjection's columns (cull_previous_view_projection).
    float4 previousViewProjectionColumns[4];
};

[[vk::binding(BINDING_CULL_VIEWS, 0)]] ConstantBuffer<CullViews> u_cull;

// The matrix of the four columns `c`.
float4x4 cull_matrix(float4 c0, float4 c1, float4 c2, float4 c3)
{
    return transpose(float4x4(c0, c1, c2, c3));
}

// The view-projection of the frame the depth pyramid was built in.
float4x4 cull_previous_view_projection()
{
    return cull_matrix(u_cull.previousViewProjectionColumns[0],
                       u_cull.previousViewProjectionColumns[1],
                       u_cull.previousViewProjectionColumns[2],
                       u_cull.previousViewProjectionColumns[3]);
}

// The view at `index`.
CullView load_cull_view(uint index)
{
    CullViewData data = u_cull.views[index];
    CullView view;
    view.viewProjection = cull_matrix(data.viewProjectionColumns[0],
                                      data.viewProjectionColumns[1],
                                      data.viewProjectionColumns[2],
                                      data.viewProjectionColumns[3]);
    view.planes = data.planes;
    view.flags = data.flags;
    view.eye = data.eye;
    return view;
}

// boundsMin.w holds the member's view index, boundsMax.w its first record
// slot, as the bits of a uint. clusterFlags bit 0: the clusters may be culled
// by their cones. errorScale: how much the world matrix grows a length at
// most. worldRows: the first three rows of the world matrix.
struct CullMember
{
    float4 boundsMin;
    float4 boundsMax;
    uint indexCount;
    uint firstIndex;
    int baseVertex;
    uint drawIndex;
    uint firstCluster;
    uint clusterCount;
    uint clusterFlags;
    float errorScale;
    float4 worldRows[3];
};

// Eight words, the 32 bytes of rendering_engine::gpu_cull_batch: the
// padding is single words, since a uint3 would be aligned to 16 bytes under
// std430 and stretch the stride to 48.
struct CullBatch
{
    uint firstMember;
    uint memberCount;
    uint firstRecord;
    uint view;
    uint recordCount;
    uint vertexWords;
    // 1 where the device honours no first instance: each record lands at its
    // own slot, a slot the culling dropped holding an empty record, and the
    // pass names each slot's draw by a pushed index (firstInstance 0).
    uint fixedSlots;
    uint padding1;
};

// rendering_engine::gpu_cluster: the object-space box with the first index
// (relative to the mesh's) in boundsMin.w and the index count in boundsMax.w,
// as the bits of a uint, the cone's apex with its cutoff in w and axis, the
// spheres its level-of-detail error and its parent's are measured in, and the
// two errors in errors.xy.
struct CullCluster
{
    float4 boundsMin;
    float4 boundsMax;
    float4 coneApex;
    float4 coneAxis;
    float4 lodSphere;
    float4 parentSphere;
    float4 errors;
};

// VkDrawIndexedIndirectCommand: 20 bytes, the stride the draws take.
struct IndirectRecord
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
};

// Bits of a member's verdict (the first counts.x words of the verdicts).
#define CULL_KEEP 1u
#define CULL_VISIBLE 2u
#define CULL_DRAWN_BEFORE 4u

[[vk::binding(BINDING_CULL_DEPTH_PYRAMID, 0)]] Texture2D depthPyramidTexture;
[[vk::binding(BINDING_CULL_DEPTH_PYRAMID + BINDING_SAMPLER_OFFSET, 0)]] SamplerState depthPyramidSampler;

// The CPU's test (core::math::frustum::intersects): a box is culled when it
// lies wholly behind one of the six planes.
bool cull_in_frustum(CullView view, float3 boxMin, float3 boxMax)
{
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = view.planes[i];
        float3 positive = float3(plane.x >= 0.0 ? boxMax.x : boxMin.x,
                                 plane.y >= 0.0 ? boxMax.y : boxMin.y,
                                 plane.z >= 0.0 ? boxMax.z : boxMin.z);
        if (dot(plane.xyz, positive) + plane.w < 0.0)
        {
            return false;
        }
    }
    return true;
}

float cull_pyramid_depth(int2 texel, int level)
{
    return depthPyramidTexture.Load(int3(texel, level)).r;
}

// Conservative: the box's eight corners are projected through
// viewProjection, and the box is hidden only when its nearest depth lies
// past the farthest depth the pyramid holds anywhere under its screen
// rectangle, grown by a pixel. A box that reaches the camera plane or the
// near plane is never hidden.
bool cull_occluded(float4x4 viewProjection, float3 boxMin, float3 boxMax)
{
    uint levels = u_cull.pyramid.x;
    if (levels == 0u)
    {
        return false;
    }
    float2 lowest = (float2)1.0e30;
    float2 highest = (float2)-1.0e30;
    float nearest = DEPTH_FAR;
    for (int corner = 0; corner < 8; ++corner)
    {
        float3 position = float3((corner & 1) != 0 ? boxMax.x : boxMin.x,
                                 (corner & 2) != 0 ? boxMax.y : boxMin.y,
                                 (corner & 4) != 0 ? boxMax.z : boxMin.z);
        float4 clip = mul(viewProjection, float4(position, 1.0));
        if (clip.w <= 1.0e-5)
        {
            return false;
        }
        float3 ndc = clip.xyz / clip.w;
        // y-up NDC to a top-left texture origin (include/coordinates.hlsli).
        float2 uv = ndc_to_uv(ndc.xy);
        lowest = min(lowest, uv);
        highest = max(highest, uv);
        nearest = depth_nearest(nearest, ndc.z);
    }
    if (!depth_is_nearer(DEPTH_NEAR, nearest, 0.0))
    {
        return false;
    }

    float2 size = float2(u_cull.pyramid.zw);
    float2 first = clamp(lowest * size - 1.0, (float2)0.0, size - 1.0);
    float2 last = clamp(highest * size + 1.0, (float2)0.0, size - 1.0);
    float2 extent = last - first;
    // The level at which the rectangle spans no more than two texels a
    // side, so its four corner texels cover all of it.
    int level = int(ceil(log2(max(max(extent.x, extent.y), 1.0))));
    level = clamp(level, 0, int(levels) - 1);
    int2 levelSize = max(int2(u_cull.pyramid.zw) >> level, (int2)1);
    int2 a = min(int2(first) >> level, levelSize - 1);
    int2 b = min(int2(last) >> level, levelSize - 1);
    float farthest =
        depth_farthest(depth_farthest(cull_pyramid_depth(a, level), cull_pyramid_depth(int2(b.x, a.y), level)),
                       depth_farthest(cull_pyramid_depth(int2(a.x, b.y), level), cull_pyramid_depth(b, level)));
    // A margin above the depth buffer's precision keeps a box that touches
    // its occluder drawn: a ten-thousandth of the distance, since reversed
    // depth is one over it, and what rounding leaves of an orthographic
    // view's far depths.
    return depth_is_nearer(farthest, nearest, nearest * 1.0e-4 + 5.0e-7);
}

#endif // AE_GPU_CULL_HLSLI
