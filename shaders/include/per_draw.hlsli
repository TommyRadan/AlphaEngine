// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The per-draw data of every placed 3D draw: its record in the frame's
// draw-data buffer, selected by the draw index the draw pushes
// (rendering_engine::gpu_draw_data, renderables/draw_data.hpp). The
// depth-only shadow pipelines and the velocity pass read the same records,
// so a draw's data serves every pass unchanged.
//
// The draw-data group sits at group 1 (the per-draw slot of every 3D
// material and shadow pipeline): the records at BINDING_DRAWS and the
// frame's joint palettes at BINDING_PER_DRAW_JOINTS. The draw index is the
// pipeline's push constants (offset 0, four bytes, vertex + fragment), plus,
// in a vertex stage, the instance index (see draw_record below).
//
// A stage reads its draw through a DrawData it loads once, with
// draw_record(instance) in a vertex stage or draw_record_pushed() in a
// fragment stage:
// - normalMatrix is the inverse-transpose of the model's upper-left 3x3,
//   computed once per draw on the CPU and widened to a float4x4; read it
//   as (float3x3)draw.normalMatrix. It keeps shading normals perpendicular
//   under non-uniform scale without an inverse per vertex.
// - previousModelMatrix is the model matrix of the previous frame, which
//   the velocity pass reprojects the vertex through.
// - joints holds, for a skinned draw, where its current (x) and previous
//   (y) palettes start in the joint buffer and how many matrices each has
//   (z); w holds the flags (renderables/draw_data.hpp, draw_data_flags) in
//   its low bits and the draw's material slot above them.
// - lightmapScaleOffset and lightmap place a lightmapped draw's lightmap
//   (include/baked_lighting.hlsli): its UV's scale and offset onto its
//   page, and the page (x), the last mip level the lightmap fills (y), what
//   the draw adds to its vertex index to find its lightmap UV (z) and the
//   share of the page the lightmap fills, as float bits (w).
//
// SKINNED declares skin_matrix(), which blends the four joints a vertex
// names by its weights from the draw's current palette, and
// previous_skin_matrix(), the same from its previous one. Each palette
// entry maps the mesh's bind-pose space onto the joint's pose in the mesh
// node's space; the model matrix is applied on top as usual.
#ifndef AE_PER_DRAW_HLSLI
#define AE_PER_DRAW_HLSLI

#include "include/bindings.hlsli"

struct DrawData
{
    float4x4 modelMatrix;
    float4x4 normalMatrix;
    float4x4 previousModelMatrix;
    uint4 joints;
    float4 lightmapScaleOffset;
    uint4 lightmap;
};

struct DrawIndex
{
    uint index;
};

[[vk::push_constant]] ConstantBuffer<DrawIndex> u_draw_index;

[[vk::binding(BINDING_DRAWS, 1)]] StructuredBuffer<DrawData> u_draws;

// A draw's record is its pushed index plus its instance index (the vertex
// stage's SV_InstanceID, which includes the draw's first instance): a
// direct draw pushes its own index and draws instance 0, while an indirect
// draw a culling pass wrote pushes 0 and names its record by its first
// instance, so one indirect call covers many draws.
DrawData draw_record(uint instance)
{
    return u_draws[u_draw_index.index + instance];
}

// The record of a direct draw from its pushed index alone, for a fragment
// stage, which has no instance index.
DrawData draw_record_pushed()
{
    return u_draws[u_draw_index.index];
}

// The slot of the draw's material in its template's record table: the bits
// of the record's flags word (joints.w) from bit 8 up; its low bits are the
// draw_data_flags. A material drawing by index reads its instance's record
// there (include/per_material.hlsli).
uint draw_material_slot(DrawData draw)
{
    return draw.joints.w >> 8u;
}

#ifdef SKINNED
[[vk::binding(BINDING_PER_DRAW_JOINTS, 1)]] StructuredBuffer<float4x4> u_joints;

// Linear blend skinning: the weighted sum of the vertex's four joint
// matrices from the palette starting at @p first. An index past the end of
// the palette (a mesh drawn with the wrong skin) is clamped to the last
// joint rather than read out of bounds.
float4x4 blend_joints(DrawData draw, uint first, uint4 joints, float4 weights)
{
    uint last = max(draw.joints.z, 1u) - 1u;
    return weights.x * u_joints[first + min(joints.x, last)] + weights.y * u_joints[first + min(joints.y, last)] +
           weights.z * u_joints[first + min(joints.z, last)] + weights.w * u_joints[first + min(joints.w, last)];
}

float4x4 skin_matrix(DrawData draw, uint4 joints, float4 weights)
{
    return blend_joints(draw, draw.joints.x, joints, weights);
}

float4x4 previous_skin_matrix(DrawData draw, uint4 joints, float4 weights)
{
    return blend_joints(draw, draw.joints.y, joints, weights);
}
#endif

#endif // AE_PER_DRAW_HLSLI
