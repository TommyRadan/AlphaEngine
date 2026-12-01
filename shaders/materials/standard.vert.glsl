// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#version 450

// PBR metal/roughness surface: world-space position, normal and (with
// HAS_TANGENTS) tangent frame for the fragment stage, plus the camera
// position the per-frame block carries.
//
// Keywords (injected as defines by standard_material's template):
// HAS_TANGENTS declares the tangent attribute at location 3 and forwards
// it; without it the pipeline reads a position+uv+normal record and
// normal mapping is off. SKINNED declares the joint indices (location 4)
// and weights (location 5) of the position+uv+normal+tangent+skin record
// and moves the vertex by the per-draw joint palette
// (include/per_draw.glsl) before the model matrix. INSTANCED reads each
// instance's model matrix (locations 6-9) and tint (10) from the
// per-instance stream and places the vertex by it instead of the draw's.

#include "include/per_frame.glsl"
// An instanced draw is a direct draw whose instance index counts its
// instances, so it reads its record at the pushed index alone.
#ifdef INSTANCED
#define PER_DRAW_PUSHED_INDEX
#endif
#include "include/per_draw.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec3 normal;
#ifdef HAS_TANGENTS
layout(location = 3) in vec4 tangent;
#endif
#ifdef SKINNED
layout(location = 4) in uvec4 joints;
layout(location = 5) in vec4 weights;
#endif
#ifdef INSTANCED
// The per-instance record (mesh_instance): the instance's model matrix, a
// column per attribute, and its tint.
layout(location = 6) in vec4 instanceModel0;
layout(location = 7) in vec4 instanceModel1;
layout(location = 8) in vec4 instanceModel2;
layout(location = 9) in vec4 instanceModel3;
layout(location = 10) in vec4 instanceTint;
#endif

layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
layout(location = 2) out vec2 texCoord;
layout(location = 3) out vec3 cameraPosition;
#ifdef HAS_TANGENTS
layout(location = 4) out vec4 worldTangent;
#endif
#ifdef INSTANCED
layout(location = 5) flat out vec4 tint;
#endif

// The depth pre-pass runs this same module in a depth-only pipeline and
// the scene pass then compares against the depth it wrote, so the clip
// position must come out bit-identical in both pipelines.
invariant gl_Position;

void main()
{
#ifdef SKINNED
    // The palette maps the bind pose into the mesh node's space, so the
    // skinned vertex then rides the model matrix like any other. Joints
    // are rigid (rotation, translation, uniform scale), so mat3(skin)
    // carries the normal and tangent directions; the fragment stage
    // renormalises them.
    mat4 skin = skin_matrix(joints, weights);
    vec4 localPosition = skin * vec4(position, 1.0);
    vec3 localNormal = mat3(skin) * normal;
#else
    vec4 localPosition = vec4(position, 1.0);
    vec3 localNormal = normal;
#endif

#ifdef INSTANCED
    // The instance's own placement stands in for the draw's: its normal
    // matrix, the inverse-transpose of its 3x3, is worked out per vertex,
    // as no per-instance record holds one.
    mat4 modelMatrix = mat4(instanceModel0, instanceModel1, instanceModel2, instanceModel3);
    mat3 normalMatrix = transpose(inverse(mat3(modelMatrix)));
    tint = instanceTint;
#else
    mat4 modelMatrix = u_draw.modelMatrix;
    // The per-draw normal matrix is the inverse-transpose of the
    // model's 3x3, so non-uniform scale does not skew the normal.
    mat3 normalMatrix = mat3(u_draw.normalMatrix);
#endif
    vec4 world = modelMatrix * localPosition;
    worldPosition = world.xyz;
    worldNormal = normalMatrix * localNormal;
#ifdef HAS_TANGENTS
    // The tangent is a direction along the surface, so it rides
    // the model matrix directly; the handedness sign passes
    // through in .w to rebuild the bitangent.
#ifdef SKINNED
    vec3 localTangent = mat3(skin) * tangent.xyz;
#else
    vec3 localTangent = tangent.xyz;
#endif
    worldTangent = vec4(mat3(modelMatrix) * localTangent, tangent.w);
#endif
    texCoord = uv;
    cameraPosition = u_frame.cameraPosition.xyz;
    gl_Position = u_frame.viewProjectionMatrix * world;
}
