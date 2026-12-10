// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The light leaving a point of a mesh the surface cache holds
// (rendering_engine/lighting/surface_cache.hpp), as a ray that hit it reads
// it: the instance's record names its run of cards
// (rendering_engine::gpu_surface_instance_record, gpu_surface_card_record);
// the cards are tried from the one whose face the point's normal looks out
// of most, and the first whose capture saw a surface at the point's depth
// gives the radiance of its texel. A shader that includes it declares the
// records (include/surface_cache_records.hlsli) and the cache's textures
// first, as surfaceInstances
// (StructuredBuffer<InstanceRecord>), surfaceCards
// (StructuredBuffer<CardRecord>), cacheNormalDepth and cacheRadiance
// (Texture2D<float4>).
#ifndef AE_SURFACE_CACHE_LOOKUP_HLSLI
#define AE_SURFACE_CACHE_LOOKUP_HLSLI

#include "include/coordinates.hlsli"
#include "include/surface_cache_records.hlsli"

// The depth along a card within which a captured surface is the point.
static const float SURFACE_CACHE_DEPTH_TOLERANCE = 0.05;

// How far the point's normal looks out of card face `face`.
float surface_card_facing(uint face, float3 objectNormal)
{
    uint axis = face / 2u;
    float side = (face & 1u) == 0u ? 1.0 : -1.0;
    return objectNormal[axis] * side;
}

// The radiance a card's capture holds at the object point, when it saw a
// surface there, within `slack` of it in object units beside the card's own
// depth tolerance (a hit a ray only finds to within some distance, as a
// sphere trace through a distance field does).
bool surface_card_radiance(CardRecord card, float3 objectPoint, float slack, out float3 radiance)
{
    radiance = float3(0.0, 0.0, 0.0);
    float4 clip = mul(card.objectToCard, float4(objectPoint, 1.0));
    float3 ndc = clip.xyz / clip.w;
    // The slack in the card's units along each of its axes.
    float3 reach = slack * float3(length(card.objectToCard[0].xyz),
                                  length(card.objectToCard[1].xyz),
                                  length(card.objectToCard[2].xyz));
    if (any(abs(ndc.xy) > 1.0 + reach.xy) || ndc.z < -reach.z || ndc.z > 1.0 + reach.z)
    {
        return false;
    }
    float2 uv = ndc_to_uv(clamp(ndc.xy, -1.0, 1.0));
    int2 texel = int2(card.tile.xy + min(uv * card.tile.zw, card.tile.zw - 1.0));
    float4 normalDepth = cacheNormalDepth.Load(int3(texel, 0));
    float4 light = cacheRadiance.Load(int3(texel, 0));
    if (light.a < 0.5 || abs(normalDepth.w - saturate(ndc.z)) > SURFACE_CACHE_DEPTH_TOLERANCE + reach.z)
    {
        return false;
    }
    radiance = light.rgb;
    return true;
}

// The radiance leaving world point p, whose normal in its mesh's object
// space is objectNormal, of instance `instance`, within `slack` world units
// of it; false where the cache holds no card that saw it.
bool surface_cache_radiance(uint instance, float3 p, float3 objectNormal, float slack, out float3 radiance)
{
    radiance = float3(0.0, 0.0, 0.0);
    InstanceRecord record = surfaceInstances[instance];
    if (record.cardCount == 0u)
    {
        return false;
    }
    float3 objectPoint = mul(record.worldToObject, float4(p, 1.0)).xyz;
    float objectSlack = slack * length(record.worldToObject[0].xyz);
    // The cards in order of how far the normal looks out of their faces:
    // at most six, so a selection a pass at a time.
    uint tried = 0u;
    for (uint attempt = 0u; attempt < min(record.cardCount, 6u); ++attempt)
    {
        float best = -2.0;
        uint bestCard = record.cardCount;
        for (uint i = 0u; i < record.cardCount; ++i)
        {
            if ((tried & (1u << i)) != 0u)
            {
                continue;
            }
            float facing = surface_card_facing(surfaceCards[record.firstCard + i].face, objectNormal);
            if (facing > best)
            {
                best = facing;
                bestCard = i;
            }
        }
        if (bestCard == record.cardCount || best <= 0.0)
        {
            return false;
        }
        tried |= 1u << bestCard;
        if (surface_card_radiance(surfaceCards[record.firstCard + bestCard], objectPoint, objectSlack, radiance))
        {
            return true;
        }
    }
    return false;
}

#endif // AE_SURFACE_CACHE_LOOKUP_HLSLI
