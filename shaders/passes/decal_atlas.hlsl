// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Resamples one of a decal's maps into one mip level of one layer of the
// decal atlas (rendering_engine::decal_atlas), reading the map through its
// own sampling state. Drawn over the shared fullscreen triangle, whose
// texture coordinates step one texel of the level per pixel, so the
// source's own mip chain filters it down to the level's size. A missing
// map is bound as a one-texel constant. The path tracer's map array
// (rendering_engine::path_tracing_map_array) resamples its materials' maps
// into its layers through the same draw.

#include "include/bindings.hlsli"
#include "include/fullscreen.hlsli"

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(0 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState source_sampler;

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    return source.Sample(source_sampler, input.texCoord);
}
