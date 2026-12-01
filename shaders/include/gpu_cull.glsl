// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The GPU culling kernels' shared declarations (see
// rendering_engine::gpu_culling, passes/gpu_culling.hpp): the views a
// dispatch tests against, the members and batches of the pass's cull plan
// (passes/cull_plan.hpp), each member's verdict and the indirect records the
// compaction writes.
#ifndef AE_GPU_CULL_GLSL
#define AE_GPU_CULL_GLSL

#include "include/bindings.glsl"

// Must match rendering_engine::max_cull_views.
#define MAX_CULL_VIEWS 32

// flags.x: the phase (0 a single phase, 1 the first of two, 2 the second);
// flags.y: whether the second phase tests the depth pyramid.
struct CullView
{
    mat4 viewProjection;
    vec4 planes[6];
    uvec4 flags;
};

// counts.x: the member count; counts.y: the batch count. pyramid.x: the
// depth pyramid's level count (0 for none); pyramid.zw: its first level's
// size, the scene depth's.
layout(set = 0, binding = BINDING_CULL_VIEWS, std140) uniform CullViews
{
    CullView views[MAX_CULL_VIEWS];
    uvec4 counts;
    uvec4 pyramid;
} u_cull;

// boundsMin.w holds the member's view index, as the bits of a uint.
struct CullMember
{
    vec4 boundsMin;
    vec4 boundsMax;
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

#endif // AE_GPU_CULL_GLSL
