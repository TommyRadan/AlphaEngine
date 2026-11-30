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
// draw in nonuniformEXT.
#ifndef AE_BINDLESS_GLSL
#define AE_BINDLESS_GLSL

#extension GL_EXT_nonuniform_qualifier : require

#include "include/bindings.glsl"

layout(set = BINDING_BINDLESS_SET, binding = BINDING_BINDLESS_TEXTURES) uniform texture2D bindless_textures_2d[];
layout(set = BINDING_BINDLESS_SET, binding = BINDING_BINDLESS_TEXTURES) uniform texture2DArray bindless_textures_2d_array[];
layout(set = BINDING_BINDLESS_SET, binding = BINDING_BINDLESS_TEXTURES) uniform textureCube bindless_textures_cube[];
layout(set = BINDING_BINDLESS_SET, binding = BINDING_BINDLESS_TEXTURES) uniform texture3D bindless_textures_3d[];
layout(set = BINDING_BINDLESS_SET, binding = BINDING_BINDLESS_SAMPLERS) uniform sampler bindless_samplers[];

// A 2D texture of the table sampled through a sampler of the table.
vec4 bindless_sample_2d(uint texture_index, uint sampler_index, vec2 uv)
{
    return texture(sampler2D(bindless_textures_2d[nonuniformEXT(texture_index)],
                             bindless_samplers[nonuniformEXT(sampler_index)]),
                   uv);
}

#endif // AE_BINDLESS_GLSL
