// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The per-draw data of every placed 3D draw: its record in the frame's
// draw-data buffer, selected by the draw index the draw pushes
// (rendering_engine::gpu_draw_data, renderables/draw_data.hpp). The
// depth-only shadow pipelines and the velocity pass read the same records,
// so a draw's data serves every pass unchanged.
//
// The draw-data group sits at set 1 (the per-draw slot of every 3D
// material and shadow pipeline): the records at BINDING_DRAWS and the
// frame's joint palettes at BINDING_PER_DRAW_JOINTS. The draw index is the
// pipeline's push constants (offset 0, four bytes, vertex + fragment), plus,
// in a vertex stage, the instance index (see u_draw below).
//
// u_draw names the draw's record, so a stage reads u_draw.modelMatrix as
// it would a block of its own:
// - normalMatrix is the inverse-transpose of the model's upper-left 3x3,
//   computed once per draw on the CPU and widened to a mat4; read it as
//   mat3(u_draw.normalMatrix). It keeps shading normals perpendicular
//   under non-uniform scale without an inverse() per vertex.
// - previousModelMatrix is the model matrix of the previous frame, which
//   the velocity pass reprojects the vertex through.
// - joints holds, for a skinned draw, where its current (x) and previous
//   (y) palettes start in the joint buffer and how many matrices each has
//   (z); w holds the flags (renderables/draw_data.hpp, draw_data_flags) in
//   its low bits and the draw's material slot above them.
//
// SKINNED declares skin_matrix(), which blends the four joints a vertex
// names by its weights from the draw's current palette, and
// previous_skin_matrix(), the same from its previous one. Each palette
// entry maps the mesh's bind-pose space onto the joint's pose in the mesh
// node's space; the model matrix is applied on top as usual.
#ifndef AE_PER_DRAW_GLSL
#define AE_PER_DRAW_GLSL

#include "include/bindings.glsl"

struct DrawData
{
    mat4 modelMatrix;
    mat4 normalMatrix;
    mat4 previousModelMatrix;
    uvec4 joints;
};

layout(push_constant) uniform DrawIndex
{
    uint index;
} u_draw_index;

// Read-only, so the vertex stage needs no store / atomic support.
layout(set = 1, binding = BINDING_DRAWS, std430) readonly buffer DrawRecords
{
    DrawData records[];
} u_draws;

// A draw's record is its pushed index plus its instance index: a direct draw
// pushes its own index and draws instance 0, while an indirect draw a culling
// pass wrote pushes 0 and names its record by its first instance, so one
// indirect call covers many draws. A fragment stage has no instance index; it
// defines PER_DRAW_PUSHED_INDEX before including this file and reads the
// pushed index alone, which only a direct draw can use.
#ifdef PER_DRAW_PUSHED_INDEX
#define u_draw (u_draws.records[u_draw_index.index])
#else
#define u_draw (u_draws.records[u_draw_index.index + uint(gl_InstanceIndex)])
#endif

// The slot of the draw's material in its template's record table: the bits
// of the record's flags word (joints.w) from bit 8 up; its low bits are the
// draw_data_flags. A material drawing by index reads its instance's record
// there (include/per_material.glsl).
#define u_draw_material_slot (u_draw.joints.w >> 8u)

// The vertex stage of a template drawing by index (AE_MATERIAL_VERTEX_STAGE,
// which the template defines with AE_MATERIAL_BY_INDEX) hands the slot to
// the fragment stage, which has no instance index to find the draw with, as
// ae_material_slot at BINDING_MATERIAL_SLOT_LOCATION: the shader's own main
// runs inside one that writes it first, so a material's vertex stage needs
// nothing but this include to draw by index.
#if defined(AE_MATERIAL_BY_INDEX) && defined(AE_MATERIAL_VERTEX_STAGE)
layout(location = BINDING_MATERIAL_SLOT_LOCATION) flat out uint ae_material_slot;
void ae_material_vertex_main();
void main()
{
    ae_material_slot = u_draw_material_slot;
    ae_material_vertex_main();
}
#define main ae_material_vertex_main
#endif

#ifdef SKINNED
layout(set = 1, binding = BINDING_PER_DRAW_JOINTS, std430) readonly buffer JointMatrices
{
    mat4 jointMatrices[];
} u_joints;

// Linear blend skinning: the weighted sum of the vertex's four joint
// matrices from the palette starting at @p first. An index past the end of
// the palette (a mesh drawn with the wrong skin) is clamped to the last
// joint rather than read out of bounds.
mat4 blend_joints(uint first, uvec4 joints, vec4 weights)
{
    uint last = max(u_draw.joints.z, 1u) - 1u;
    return weights.x * u_joints.jointMatrices[first + min(joints.x, last)] +
           weights.y * u_joints.jointMatrices[first + min(joints.y, last)] +
           weights.z * u_joints.jointMatrices[first + min(joints.z, last)] +
           weights.w * u_joints.jointMatrices[first + min(joints.w, last)];
}

mat4 skin_matrix(uvec4 joints, vec4 weights)
{
    return blend_joints(u_draw.joints.x, joints, weights);
}

mat4 previous_skin_matrix(uvec4 joints, vec4 weights)
{
    return blend_joints(u_draw.joints.y, joints, weights);
}
#endif

#endif // AE_PER_DRAW_GLSL
