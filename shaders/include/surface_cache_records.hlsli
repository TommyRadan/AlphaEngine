// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The records a ray reads the surface cache through
// (rendering_engine::gpu_surface_instance_record and
// gpu_surface_card_record, std430), apart from the lookup
// (include/surface_cache_lookup.hlsli) so a shader can declare its buffers
// of them before it includes the lookup.
#ifndef AE_SURFACE_CACHE_RECORDS_HLSLI
#define AE_SURFACE_CACHE_RECORDS_HLSLI

struct InstanceRecord
{
    float4x4 worldToObject;
    uint firstCard;
    uint cardCount;
    uint pad0;
    uint pad1;
};

struct CardRecord
{
    float4x4 objectToCard;
    // The tile's first texel in xy, the card's texels in zw.
    float4 tile;
    uint face;
    uint pad0;
    uint pad1;
    uint pad2;
};

#endif // AE_SURFACE_CACHE_RECORDS_HLSLI
