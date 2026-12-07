// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The placement of an instance of an instanced draw (INSTANCED), which the
// lit vertex stage (include/lit_vertex.hlsli) and a material graph's shadow
// caster (include/material_graph_caster.hlsli) read from the per-instance
// stream: the model matrix whose four columns are a record's first four
// attributes (rendering_engine::mesh_instance), and the inverse-transpose
// its normals turn by, worked out per vertex, as no record holds one.
#ifndef AE_INSTANCE_MATRIX_HLSLI
#define AE_INSTANCE_MATRIX_HLSLI

// The model matrix of the columns c0 to c3.
float4x4 instance_model_matrix(float4 c0, float4 c1, float4 c2, float4 c3)
{
    return transpose(float4x4(c0, c1, c2, c3));
}

// The inverse-transpose of m: its columns are the cross products of the
// pairs of m's columns over its determinant.
float3x3 inverse_transpose(float3x3 m)
{
    float3x3 columns = transpose(m);
    float3 c0 = columns[0];
    float3 c1 = columns[1];
    float3 c2 = columns[2];
    float3 r0 = cross(c1, c2);
    float determinant = dot(c0, r0);
    return transpose(float3x3(r0, cross(c2, c0), cross(c0, c1))) / determinant;
}

#endif // AE_INSTANCE_MATRIX_HLSLI
