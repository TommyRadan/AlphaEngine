// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The bindless tier's tables (rendering_engine/gpu/bindless.hpp): every
// sampled texture and every sampler the device holds, in the bind group
// at BINDING_BINDLESS_SET. A pipeline that includes this file lists
// gpu::device::bindless_bind_group_layout at that group and the pass binds
// gpu::device::bindless_bind_group there. The texture table is declared
// once per image type a shader may read, all at one binding; an index
// must name a texture of the type it is read as, and only indices the
// CPU handed over (gpu::device::texture_bindless_index,
// sampler_bindless_index) may be read. Wrap an index that varies within a
// draw in NonUniformResourceIndex.
#ifndef AE_BINDLESS_HLSLI
#define AE_BINDLESS_HLSLI

#include "include/bindings.hlsli"

[[vk::binding(BINDING_BINDLESS_TEXTURES, BINDING_BINDLESS_SET)]] Texture2D bindless_textures_2d[];
[[vk::binding(BINDING_BINDLESS_TEXTURES, BINDING_BINDLESS_SET)]] Texture2DArray bindless_textures_2d_array[];
[[vk::binding(BINDING_BINDLESS_TEXTURES, BINDING_BINDLESS_SET)]] TextureCube bindless_textures_cube[];
[[vk::binding(BINDING_BINDLESS_TEXTURES, BINDING_BINDLESS_SET)]] Texture3D bindless_textures_3d[];
[[vk::binding(BINDING_BINDLESS_SAMPLERS, BINDING_BINDLESS_SET)]] SamplerState bindless_samplers[];

// A 2D texture of the table sampled through a sampler of the table.
float4 bindless_sample_2d(uint texture_index, uint sampler_index, float2 uv)
{
    return bindless_textures_2d[NonUniformResourceIndex(texture_index)].Sample(
        bindless_samplers[NonUniformResourceIndex(sampler_index)], uv);
}

#endif // AE_BINDLESS_HLSLI
