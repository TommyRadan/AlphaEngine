// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The vertex stage of the lit surfaces, the standard material
// (materials/standard.hlsl) and the material graphs
// (include/material_graph.hlsli), which run the same lighting
// (include/lit_shading.hlsli) over what it hands the fragment stage: the
// world position, normal and tangent frame, the texture coordinate, the
// camera position and the draw's baked lighting coordinate
// (include/baked_lighting.hlsli). The keywords it reads:
//   HAS_TANGENTS          the tangent (location 3) rides the model matrix
//                         to the fragment stage, for normal mapping
//   SKINNED               the joint indices (location 4) and weights (5)
//                         of the skinned record move the vertex by the
//                         draw's joint palette (include/per_draw.hlsli)
//                         before the model matrix
//   INSTANCED             each instance's model matrix (locations 6-9) and
//                         tint (10) come from the per-instance stream and
//                         place the vertex instead of the draw's
//   USE_VOLUME            the length of each axis of the model matrix is
//                         handed to the fragment stage, which scales the
//                         volume's thickness by it
//   AE_MATERIAL_BY_INDEX  the draw's material slot is handed to the
//                         fragment stage, which reads its material's record
//                         at it
//   AE_MESH_SHADER        the stage is compiled as the mesh stage of a mesh
//                         pipeline (ms_main below), which draws a cluster the
//                         GPU culling kept: it reads the cluster's vertices
//                         from the mesh arena and runs lit_vertex on each
//   AE_VERTEX_DISPLACEMENT the material moves each vertex in the world once
//                         it is placed: its source defines displace_vertex,
//                         declared below, after including this file
//   AE_VERTEX_DEFORMATION the material moves each vertex in the mesh's own
//                         space before it is placed: its source defines
//                         deform_vertex, declared below, after including
//                         this file (the animated instances' animation
//                         textures)
//   AE_VERTEX_JOINTS      the joint indices (location 4) and weights (5) are
//                         read without SKINNED, for deform_vertex to skin by
//   AE_INSTANCE_ANIMATION with INSTANCED, each instance's animation
//                         (rendering_engine::instance_animation) comes from
//                         the per-instance stream after its tint: its clip
//                         (11), the clip it blends toward (12), its box's
//                         minimum with the blend (13) and maximum with the
//                         draw's vertex base (14)
//   AE_OBJECT_FRAME       the draw's frame is handed to the fragment stage:
//                         the origin of its model matrix and each of its
//                         axes, in the world, so the fragment stage can
//                         work in the mesh's own space (the eye material)
#ifndef AE_LIT_VERTEX_HLSLI
#define AE_LIT_VERTEX_HLSLI

#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#include "include/per_draw.hlsli"
#include "include/baked_lighting.hlsli"

struct vertex_input
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float3 normal : NORMAL;
#ifdef HAS_TANGENTS
    [[vk::location(3)]] float4 tangent : TANGENT;
#endif
#if defined(SKINNED) || defined(AE_VERTEX_JOINTS)
    [[vk::location(4)]] uint4 joints : BLENDINDICES;
    [[vk::location(5)]] float4 weights : BLENDWEIGHT;
#endif
#ifdef INSTANCED
    // The per-instance record (mesh_instance): the instance's model matrix,
    // a column per attribute, and its tint.
    [[vk::location(6)]] float4 instanceModel0 : INSTANCE_MODEL0;
    [[vk::location(7)]] float4 instanceModel1 : INSTANCE_MODEL1;
    [[vk::location(8)]] float4 instanceModel2 : INSTANCE_MODEL2;
    [[vk::location(9)]] float4 instanceModel3 : INSTANCE_MODEL3;
    [[vk::location(10)]] float4 instanceTint : INSTANCE_TINT;
#ifdef AE_INSTANCE_ANIMATION
    [[vk::location(11)]] float4 instanceClip : INSTANCE_CLIP;
    [[vk::location(12)]] float4 instanceBlendClip : INSTANCE_BLEND_CLIP;
    [[vk::location(13)]] float4 instanceBoundsMin : INSTANCE_BOUNDS_MIN;
    [[vk::location(14)]] float4 instanceBoundsMax : INSTANCE_BOUNDS_MAX;
#endif
#endif
    uint instance : SV_InstanceID;
    BAKED_LIGHTING_VERTEX_INPUT
};

struct vertex_output
{
    // The depth pre-pass runs this same stage in a depth-only pipeline and
    // the scene pass then compares against the depth it wrote, so the clip
    // position must come out bit-identical in both pipelines.
    precise float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : WORLD_POSITION;
    [[vk::location(1)]] float3 worldNormal : WORLD_NORMAL;
    [[vk::location(2)]] float2 texCoord : TEXCOORD0;
    [[vk::location(3)]] float3 cameraPosition : CAMERA_POSITION;
#ifdef HAS_TANGENTS
    [[vk::location(4)]] float4 worldTangent : WORLD_TANGENT;
#endif
#ifdef INSTANCED
    // The instance's tint, which multiplies the base colour.
    [[vk::location(5)]] nointerpolation float4 tint : INSTANCE_TINT;
#endif
#ifdef USE_VOLUME
    // The length of each axis of the draw's model matrix, which scales the
    // volume's thickness, given in the mesh's units, into world units
    // (include/transmission.hlsli).
    [[vk::location(6)]] nointerpolation float3 modelScale : MODEL_SCALE;
#endif
#ifdef AE_OBJECT_FRAME
    // The model matrix's origin and its axes, the world's images of the
    // mesh's X, Y and Z, scale included.
    [[vk::location(7)]] nointerpolation float3 objectOrigin : OBJECT_ORIGIN;
    [[vk::location(8)]] nointerpolation float3 objectAxisX : OBJECT_AXIS_X;
    [[vk::location(9)]] nointerpolation float3 objectAxisY : OBJECT_AXIS_Y;
    [[vk::location(10)]] nointerpolation float3 objectAxisZ : OBJECT_AXIS_Z;
#endif
#ifdef AE_MATERIAL_BY_INDEX
    // The draw's material slot, which the fragment stage has no instance
    // index to find itself; the member include/per_material.hlsli's
    // ae_material_fragment reads.
    [[vk::location(BINDING_MATERIAL_SLOT_LOCATION)]] nointerpolation uint ae_material_slot_varying : AE_MATERIAL_SLOT;
#endif
    BAKED_LIGHTING_VARYING
};

#ifdef INSTANCED
#include "include/instance_matrix.hlsli"
#endif

#ifdef AE_VERTEX_DISPLACEMENT
// Moves the vertex at world_position, with the world normal world_normal,
// as the material would have it: the vertex at local_position of geometry
// placed by model_matrix, drawn for the camera at camera_position. Defined
// by the material's source, after it includes the lit vertex stage; a
// graph's shadow caster runs it as well (include/material_graph_caster.hlsli).
void displace_vertex(inout float3 world_position,
                     inout float3 world_normal,
                     float3 local_position,
                     float4x4 model_matrix,
                     float3 camera_position);
#endif

#ifdef AE_VERTEX_DEFORMATION
// Moves the vertex input describes, at local_position with the normal
// local_normal and the tangent local_tangent (zero without HAS_TANGENTS),
// in the mesh's own space, before the model matrix places it. Defined by
// the material's source, after it includes the lit vertex stage; a graph's
// shadow caster runs it as well (include/material_graph_caster.hlsli).
void deform_vertex(vertex_input input,
                   inout float3 local_position,
                   inout float3 local_normal,
                   inout float3 local_tangent);
#endif

// The vertex stage's whole work, which a lit surface's vs_main returns.
vertex_output lit_vertex(vertex_input input)
{
#ifdef INSTANCED
    // An instanced draw is a direct draw whose instance index counts its
    // instances, so it reads its record at the pushed index alone.
    DrawData draw = draw_record_pushed();
#elif defined(AE_MESH_SHADER)
    // The mesh stage names the draw's record itself (ms_main).
    DrawData draw = u_draws[input.instance];
#else
    DrawData draw = draw_record(input.instance);
#endif
    vertex_output output;
#if defined(AE_MATERIAL_BY_INDEX) && defined(AE_PER_MATERIAL_HLSLI) && \
    (defined(AE_VERTEX_DEFORMATION) || defined(AE_VERTEX_DISPLACEMENT))
    // The vertex stage's own reads of the material (material_param in the
    // material's hooks) find its record at the draw's slot.
    ae_material_slot = draw_material_slot(draw);
#endif
#ifdef SKINNED
    // The palette maps the bind pose into the mesh node's space, so the
    // skinned vertex then rides the model matrix like any other. Joints
    // are rigid (rotation, translation, uniform scale), so the skin's 3x3
    // carries the normal and tangent directions; the fragment stage
    // renormalises them.
    float4x4 skin = skin_matrix(draw, input.joints, input.weights);
    float4 localPosition = mul(skin, float4(input.position, 1.0));
    float3 localNormal = mul((float3x3)skin, input.normal);
#else
    float4 localPosition = float4(input.position, 1.0);
    float3 localNormal = input.normal;
#endif
#ifdef HAS_TANGENTS
    // The tangent is a direction along the surface, so it rides the skin
    // and the model matrix as a direction.
#ifdef SKINNED
    float3 localTangent = mul((float3x3)skin, input.tangent.xyz);
#else
    float3 localTangent = input.tangent.xyz;
#endif
#else
    float3 localTangent = (float3)0.0;
#endif
#ifdef AE_VERTEX_DEFORMATION
    deform_vertex(input, localPosition.xyz, localNormal, localTangent);
#endif

#ifdef INSTANCED
    // The instance's own placement stands in for the draw's: its normal
    // matrix, the inverse-transpose of its 3x3, is worked out per vertex,
    // as no per-instance record holds one.
    float4x4 modelMatrix =
        instance_model_matrix(input.instanceModel0, input.instanceModel1, input.instanceModel2, input.instanceModel3);
    float3x3 normalMatrix = inverse_transpose((float3x3)modelMatrix);
    output.tint = input.instanceTint;
#else
    float4x4 modelMatrix = draw.modelMatrix;
    // The per-draw normal matrix is the inverse-transpose of the
    // model's 3x3, so non-uniform scale does not skew the normal.
    float3x3 normalMatrix = (float3x3)draw.normalMatrix;
#endif
    float4 world = mul(modelMatrix, localPosition);
    float3 worldNormal = mul(normalMatrix, localNormal);
#ifdef AE_VERTEX_DISPLACEMENT
    displace_vertex(world.xyz, worldNormal, localPosition.xyz, modelMatrix, u_frame.cameraPosition.xyz);
#endif
    output.worldPosition = world.xyz;
#ifdef USE_VOLUME
    // A row of the transpose is a column of the matrix, an axis.
    float3x3 axes = transpose((float3x3)modelMatrix);
    output.modelScale = float3(length(axes[0]), length(axes[1]), length(axes[2]));
#endif
    output.worldNormal = worldNormal;
#ifdef AE_OBJECT_FRAME
    {
        // A row of the transpose is a column of the matrix, an axis.
        float3x3 frameAxes = transpose((float3x3)modelMatrix);
        output.objectOrigin = mul(modelMatrix, float4(0.0, 0.0, 0.0, 1.0)).xyz;
        output.objectAxisX = frameAxes[0];
        output.objectAxisY = frameAxes[1];
        output.objectAxisZ = frameAxes[2];
    }
#endif
#ifdef HAS_TANGENTS
    // The handedness sign passes through in .w to rebuild the bitangent.
    output.worldTangent = float4(mul((float3x3)modelMatrix, localTangent), input.tangent.w);
#endif
    output.texCoord = input.uv;
    output.cameraPosition = u_frame.cameraPosition.xyz;
    output.position = mul(u_frame.viewProjectionMatrix, world);
#ifdef AE_MATERIAL_BY_INDEX
    output.ae_material_slot_varying = draw_material_slot(draw);
#endif
    baked_lighting_vertex(draw, input, output);
    return output;
}

// The world-space normal a tangent-space normal tangentNormal (in [-1, 1])
// stands for, about the unit surface normal N and the interpolated tangent
// frame worldTangent (the tangent in xyz, the bitangent's handedness in w).
float3 perturb_normal(float3 N, float4 worldTangent, float3 tangentNormal)
{
    // Gram-Schmidt re-orthonormalize the interpolated tangent
    // against the normal, then rebuild the bitangent with the
    // stored handedness.
    float3 T = normalize(worldTangent.xyz - N * dot(N, worldTangent.xyz));
    float3 B = cross(N, T) * worldTangent.w;
    return normalize(mul(tangentNormal, float3x3(T, B, N)));
}

#ifdef AE_MESH_SHADER
// The mesh stage of a lit material's mesh pipeline: one workgroup per
// cluster the GPU culling kept in a batch (rendering_engine::gpu_culling,
// shaders/passes/gpu_cull_compact.hlsl), the batch's index pushed in place
// of a draw index. A workgroup reads its task (the cull plan's member and
// the cluster among the member's), the cluster's geometry in the mesh
// arena (rendering_engine::pack_cluster_geometry: its vertices, then its
// triangles), loads each vertex's record from the arena page and runs the
// same lit_vertex a vertex pipeline runs on it, so the two draw the same
// image. Rigid, uninstanced draws of the standard records only (position,
// uv and normal, then the tangent, which HAS_TANGENTS reads), as many words
// a record as the batch says.

// rendering_engine::gpu_cull_member, as CullMember in include/gpu_cull.hlsli.
struct MeshMember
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

// rendering_engine::gpu_cull_batch, as CullBatch.
struct MeshBatch
{
    uint firstMember;
    uint memberCount;
    uint firstRecord;
    uint view;
    uint recordCount;
    uint vertexWords;
    uint padding0;
    uint padding1;
};

[[vk::binding(BINDING_MESH_MEMBERS, 1)]] StructuredBuffer<MeshMember> u_mesh_members;
[[vk::binding(BINDING_MESH_BATCHES, 1)]] StructuredBuffer<MeshBatch> u_mesh_batches;
[[vk::binding(BINDING_MESH_TASKS, 1)]] StructuredBuffer<uint2> u_mesh_tasks;
[[vk::binding(BINDING_MESH_LAUNCHES, 1)]] StructuredBuffer<uint4> u_mesh_launches;
// rendering_engine::gpu_cluster, seven float4s a cluster.
[[vk::binding(BINDING_MESH_CLUSTERS, 1)]] StructuredBuffer<float4> u_mesh_clusters;
[[vk::binding(BINDING_MESH_CLUSTER_GEOMETRY, 1)]] StructuredBuffer<uint> u_mesh_cluster_geometry;
[[vk::binding(BINDING_MESH_VERTICES, 1)]] StructuredBuffer<uint> u_mesh_vertices;

// Must match rendering_engine::max_cluster_vertices and
// max_cluster_triangles, and the launch rows of gpu_cull_compact.hlsl.
#define AE_MESH_MAX_VERTICES 64
#define AE_MESH_MAX_TRIANGLES 124
#define AE_MESH_LAUNCH_ROW 65535u

float mesh_vertex_word(uint at)
{
    return asfloat(u_mesh_vertices[at]);
}

// The record of vertex @p vertex of the arena page, @p words 32-bit words a
// record, as the vertex input of a vertex pipeline would fetch it
// (assets::vertex_position_uv_normal and its tangent twin).
vertex_input load_mesh_vertex(uint vertex, uint words)
{
    uint at = vertex * words;
    vertex_input input = (vertex_input)0;
    input.position = float3(mesh_vertex_word(at), mesh_vertex_word(at + 1u), mesh_vertex_word(at + 2u));
    input.uv = float2(mesh_vertex_word(at + 3u), mesh_vertex_word(at + 4u));
    input.normal = float3(mesh_vertex_word(at + 5u), mesh_vertex_word(at + 6u), mesh_vertex_word(at + 7u));
#ifdef HAS_TANGENTS
    input.tangent = float4(
        mesh_vertex_word(at + 8u), mesh_vertex_word(at + 9u), mesh_vertex_word(at + 10u), mesh_vertex_word(at + 11u));
#endif
    return input;
}

[outputtopology("triangle")]
[numthreads(AE_MESH_MAX_VERTICES, 1, 1)]
void ms_main(uint3 group : SV_GroupID,
             uint lane : SV_GroupThreadID,
             out vertices vertex_output verts[AE_MESH_MAX_VERTICES],
             out indices uint3 triangles[AE_MESH_MAX_TRIANGLES])
{
    uint batchIndex = u_draw_index.index;
    uint task = group.x + group.y * AE_MESH_LAUNCH_ROW;
    // A launch spans whole rows; the workgroups past the batch's tasks
    // draw nothing.
    MeshBatch batch = u_mesh_batches[batchIndex];
    MeshMember member = (MeshMember)0;
    uint geometry = 0u;
    uint vertexCount = 0u;
    uint triangleCount = 0u;
    if (task < u_mesh_launches[batchIndex].w)
    {
        uint2 kept = u_mesh_tasks[batch.firstRecord + task];
        member = u_mesh_members[kept.x];
        uint cluster = (member.firstCluster + kept.y) * 7u;
        triangleCount = asuint(u_mesh_clusters[cluster + 1u].w) / 3u;
        geometry = asuint(u_mesh_clusters[cluster + 3u].w);
        vertexCount = u_mesh_cluster_geometry[geometry];
    }
    // Once per workgroup, before any output is written.
    SetMeshOutputCounts(vertexCount, triangleCount);

    if (lane < vertexCount)
    {
        // An index of the geometry plus its base vertex: the vertex of the
        // page, which an indexed draw's vertex index names too, but on a
        // device whose vertex index leaves the base vertex out (Direct3D
        // 12, AE_VERTEX_INDEX_EXCLUDES_BASE_VERTEX), where the index alone
        // is what its vertex stage hands the baked lighting.
        uint index = u_mesh_cluster_geometry[geometry + 1u + lane];
        uint vertex = uint(int(index) + member.baseVertex);
        vertex_input input = load_mesh_vertex(vertex, batch.vertexWords);
        input.instance = member.drawIndex;
#ifdef AE_VERTEX_INDEX_EXCLUDES_BASE_VERTEX
        input.ae_vertex_id = index;
#else
        input.ae_vertex_id = vertex;
#endif
        verts[lane] = lit_vertex(input);
    }
    for (uint t = lane; t < triangleCount; t += AE_MESH_MAX_VERTICES)
    {
        uint corners = u_mesh_cluster_geometry[geometry + 1u + vertexCount + t];
        triangles[t] = uint3(corners & 0xffu, (corners >> 8) & 0xffu, (corners >> 16) & 0xffu);
    }
}
#endif // AE_MESH_SHADER

#endif // AE_LIT_VERTEX_HLSLI
