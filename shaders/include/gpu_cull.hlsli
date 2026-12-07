// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The GPU culling kernels' shared declarations (see
// rendering_engine::gpu_culling, passes/gpu_culling.hpp): the views a
// dispatch tests against, the members and batches of the pass's cull plan
// (passes/cull_plan.hpp), each member's verdict and the indirect records the
// compaction writes.
#ifndef AE_GPU_CULL_HLSLI
#define AE_GPU_CULL_HLSLI

#include "include/bindings.hlsli"

// Must match rendering_engine::max_cull_views.
#define MAX_CULL_VIEWS 48

// flags.x: the phase (0 a single phase, 1 the first of two, 2 the second);
// flags.y: whether the second phase tests the depth pyramid.
struct CullView
{
    float4x4 viewProjection;
    float4 planes[6];
    uint4 flags;
};

// counts.x: the member count; counts.y: the batch count; counts.z: the
// compaction's workgroups along x, a row of batches. pyramid.x: the
// depth pyramid's level count (0 for none); pyramid.zw: its first level's
// size, the scene depth's.
struct CullViews
{
    CullView views[MAX_CULL_VIEWS];
    uint4 counts;
    uint4 pyramid;
};

[[vk::binding(BINDING_CULL_VIEWS, 0)]] ConstantBuffer<CullViews> u_cull;

// boundsMin.w holds the member's view index, as the bits of a uint.
struct CullMember
{
    float4 boundsMin;
    float4 boundsMax;
    uint indexCount;
    uint firstIndex;
    int baseVertex;
    uint drawIndex;
};

struct CullBatch
{
    uint firstMember;
    uint memberCount;
    uint firstRecord;
    uint view;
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

#endif // AE_GPU_CULL_HLSLI
