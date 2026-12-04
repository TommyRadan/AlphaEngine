// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Blends one mesh's morph targets into its morphed vertex stream
// (rendering_engine/morph_deformer.hpp). One invocation per vertex copies the
// base record, then adds each weight of the dispatch times its target's
// position, normal and tangent offsets, and renormalises the normal and the
// tangent's direction (its handedness, the record's w, is left alone), as
// assets::apply_morph_targets does on the CPU. The records lead with the
// position, the normal at word 5 and the tangent at word 8, where
// vertex_position_uv_normal_tangent and its skinned twin keep them.

#include "include/bindings.hlsli"

struct Params
{
    uint vertexCount;
    uint strideWords;
    // The run of the frame's weight entries this dispatch blends.
    uint firstWeight;
    uint weightCount;
};

struct Weight
{
    uint target;
    float weight;
};

// Words of one record's normal and tangent, and floats per vertex per target
// of the offsets (position, normal, tangent).
static const uint k_normal_word = 5u;
static const uint k_tangent_word = 8u;
static const uint k_offset_floats = 9u;

[[vk::binding(BINDING_MORPH_PARAMS, 0)]] ConstantBuffer<Params> u_params;
[[vk::binding(BINDING_MORPH_BASE, 0)]] StructuredBuffer<uint> u_base;
[[vk::binding(BINDING_MORPH_OFFSETS, 0)]] StructuredBuffer<float> u_offsets;
[[vk::binding(BINDING_MORPH_WEIGHTS, 0)]] StructuredBuffer<Weight> u_weights;
[[vk::binding(BINDING_MORPH_OUTPUT, 0)]] RWStructuredBuffer<uint> u_output;

float3 load_base(uint word)
{
    return asfloat(uint3(u_base[word], u_base[word + 1u], u_base[word + 2u]));
}

float3 load_offset(uint index)
{
    return float3(u_offsets[index], u_offsets[index + 1u], u_offsets[index + 2u]);
}

void store_output(uint word, float3 value)
{
    uint3 bits = asuint(value);
    u_output[word] = bits.x;
    u_output[word + 1u] = bits.y;
    u_output[word + 2u] = bits.z;
}

// @p value at unit length, or as it is when it has none.
float3 renormalised(float3 value)
{
    float length_squared = dot(value, value);
    return length_squared > 0.0 ? value * rsqrt(length_squared) : value;
}

[numthreads(64, 1, 1)]
void cs_main(uint3 thread : SV_DispatchThreadID)
{
    uint vertex = thread.x;
    if (vertex >= u_params.vertexCount)
    {
        return;
    }
    uint record = vertex * u_params.strideWords;
    for (uint word = 0u; word < u_params.strideWords; ++word)
    {
        u_output[record + word] = u_base[record + word];
    }

    float3 position = load_base(record);
    float3 normal = load_base(record + k_normal_word);
    float3 tangent = load_base(record + k_tangent_word);
    for (uint i = 0u; i < u_params.weightCount; ++i)
    {
        Weight entry = u_weights[u_params.firstWeight + i];
        uint offsets = (entry.target * u_params.vertexCount + vertex) * k_offset_floats;
        position += entry.weight * load_offset(offsets);
        normal += entry.weight * load_offset(offsets + 3u);
        tangent += entry.weight * load_offset(offsets + 6u);
    }
    store_output(record, position);
    store_output(record + k_normal_word, renormalised(normal));
    store_output(record + k_tangent_word, renormalised(tangent));
}
