// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The local reflection probes a lit material blends its specular
// reflection from (rendering_engine::reflection_probe_atlas), bound by the
// scene pass in its per-frame group (set 0): the records of the view's
// ready probes, the atlas holding their captures, and each light
// cluster's list of the probes whose box may reach it, which the light
// cluster pass wrote in blend order.
#ifndef AE_LOCAL_REFLECTIONS_HLSLI
#define AE_LOCAL_REFLECTIONS_HLSLI

#include "include/bindings.hlsli"
#include "include/light_clusters.hlsli"
#include "include/reflection_probes.hlsli"

[[vk::binding(BINDING_REFLECTION_PROBES, 0)]] StructuredBuffer<ReflectionProbe> reflection_probes;
[[vk::binding(BINDING_REFLECTION_PROBE_ATLAS, 0)]] Texture2DArray reflection_probe_atlas;
[[vk::binding(BINDING_REFLECTION_PROBE_ATLAS + BINDING_SAMPLER_OFFSET, 0)]] SamplerState
    reflection_probe_atlas_sampler;
[[vk::binding(BINDING_REFLECTION_PROBE_CLUSTERS, 0)]] StructuredBuffer<uint2> reflection_probe_clusters;
[[vk::binding(BINDING_REFLECTION_PROBE_INDICES, 0)]] StructuredBuffer<uint> reflection_probe_indices;

// The specular radiance reflected along R at worldPosition for a surface
// of perceptual roughness: the probes of the fragment's cluster, each along
// R projected onto its box and at the atlas mip of the roughness, blended in
// their order by their influence until their weights sum to 1, and
// environment for whatever weight is left.
float3 local_reflections(float3 worldPosition, float3 R, float roughness, float3 environment)
{
    float3 viewPosition = mul(u_light_clusters.view, float4(worldPosition, 1.0)).xyz;
    uint2 list = reflection_probe_clusters[light_cluster_index(viewPosition)];
    if (list.y == 0u)
    {
        return environment;
    }

    uint width;
    uint height;
    uint layers;
    uint levels;
    reflection_probe_atlas.GetDimensions(0, width, height, layers, levels);
    float mip = roughness * float(max(levels, 1u) - 1u);

    float remaining = 1.0;
    float3 reflected = (float3)0.0;
    for (uint k = 0u; k < list.y && remaining > 0.001; ++k)
    {
        ReflectionProbe probe = reflection_probes[reflection_probe_indices[list.x + k]];
        float3 localPosition = mul(probe.worldToLocal, float4(worldPosition, 1.0)).xyz;
        float influence = reflection_probe_influence(localPosition, probe.extents.xyz, probe.extents.w);
        if (influence <= 0.0)
        {
            continue;
        }
        float3x3 toLocal = (float3x3)probe.worldToLocal;
        float3 localDirection = box_project(localPosition, mul(toLocal, R), probe.extents.xyz);
        // The rotation is orthonormal: its transpose takes the direction back.
        float3 direction = mul(transpose(toLocal), localDirection);
        float2 uv = octahedral_encode(direction);
        float3 radiance =
            reflection_probe_atlas.SampleLevel(reflection_probe_atlas_sampler, float3(uv, probe.params.y), mip).rgb;
        float weight = influence * remaining;
        reflected += radiance * probe.params.x * weight;
        remaining -= weight;
    }
    return reflected + environment * remaining;
}

#endif // AE_LOCAL_REFLECTIONS_HLSLI
