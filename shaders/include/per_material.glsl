// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The per-material resources of a material template that declares them
// (rendering_engine/materials/material_parameters.hpp): its named
// parameters, its texture slots and its own keywords. The template
// compiles every variant with these defines, generated from the
// declarations, so the C++ descriptor is their one owner:
//   AE_MATERIAL_SET       the bind-group index of the per-material group;
//   AE_MATERIAL_PARAMS    the parameter block's members, in declaration
//                         order (only when there are parameters);
//   AE_MATERIAL_TEXTURES  the texture slots' declarations (only when there
//                         are slots);
// plus a flag define for each keyword the instance has set (its own, and
// an engine keyword such as a slot's USE_ALBEDO_MAP), tested with #ifdef.
//
// A shader reads the declarations only through the macros below, never
// by the names or bindings behind them:
//   material_param(name)          a parameter's value;
//   material_texture_2d(name)     a 2D slot as a sampler2D;
//   material_texture_cube(name)   a cube slot as a samplerCube.
// They are the stable contract: where the template draws by index
// (AE_MATERIAL_BY_INDEX, rendering_engine/materials/material_template.hpp)
// they read the draw's record in the template's table of every instance's
// parameters and the bindless indices of its textures instead, and the
// shaders written against them compile unchanged. The fragment stage finds
// the record by the slot the vertex stage hands it (include/per_draw.glsl),
// and indexes the bindless tables non-uniformly, since one indirect draw
// covers draws of several instances.
//
// The view, the lights and the draw's matrices come from the other
// headers, as for the built-in materials: include/per_frame.glsl (set 0),
// include/lights.glsl, include/per_draw.glsl (set 1, the draw index in the
// push constants).
#ifndef AE_PER_MATERIAL_GLSL
#define AE_PER_MATERIAL_GLSL

#include "include/bindings.glsl"

#ifndef AE_MATERIAL_SET
#define AE_MATERIAL_SET 2
#endif

#ifdef AE_MATERIAL_BY_INDEX
#include "include/bindless.glsl"

struct AeMaterialRecord
{
#ifdef AE_MATERIAL_PARAMS
    AE_MATERIAL_PARAMS
#endif
    // A texture (even) and a sampler (odd) index of the bindless tables per
    // texture slot, in slot order.
    uvec4 ae_texture_words[AE_MATERIAL_TEXTURE_WORDS];
};

layout(set = AE_MATERIAL_SET, binding = BINDING_MATERIAL_RECORDS, std430) readonly buffer AeMaterialRecords
{
    AeMaterialRecord records[];
} ae_material_records;

#ifdef AE_MATERIAL_VERTEX_STAGE
#include "include/per_draw.glsl"
#define ae_material_record (ae_material_records.records[u_draw_material_slot])
#else
layout(location = BINDING_MATERIAL_SLOT_LOCATION) flat in uint ae_material_slot;
#define ae_material_record (ae_material_records.records[ae_material_slot])
#endif

uint ae_material_texture_word(uint index)
{
    return ae_material_record.ae_texture_words[index / 4u][index % 4u];
}

#define material_param(name) (ae_material_record.name)
#define material_texture_2d(name) \
    sampler2D(bindless_textures_2d[nonuniformEXT(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name))], \
              bindless_samplers[nonuniformEXT(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name + 1u))])
#define material_texture_cube(name) \
    samplerCube(bindless_textures_cube[nonuniformEXT(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name))], \
                bindless_samplers[nonuniformEXT(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name + 1u))])
#else
#ifdef AE_MATERIAL_PARAMS
layout(set = AE_MATERIAL_SET, binding = BINDING_MATERIAL_PARAMS, std140) uniform AeMaterialParams
{
    AE_MATERIAL_PARAMS
} ae_material_params;
#endif

#ifdef AE_MATERIAL_TEXTURES
AE_MATERIAL_TEXTURES
#endif

#define material_param(name) (ae_material_params.name)
#define material_texture_2d(name) sampler2D(ae_texture_##name, ae_sampler_##name)
#define material_texture_cube(name) samplerCube(ae_texture_##name, ae_sampler_##name)
#endif

#endif // AE_PER_MATERIAL_GLSL
