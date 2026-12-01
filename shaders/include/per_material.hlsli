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
//   material_texture_2d(name)     a 2D slot's Texture2D;
//   material_texture_cube(name)   a cube slot's TextureCube;
//   material_sampler(name)        a slot's SamplerState,
// sampled as material_texture_2d(name).Sample(material_sampler(name), uv).
// They are the stable contract: where the template draws by index
// (AE_MATERIAL_BY_INDEX, rendering_engine/materials/material_template.hpp)
// they read the draw's record in the template's table of every instance's
// parameters and the bindless indices of its textures instead, and the
// shaders written against them compile unchanged, indexing the bindless
// tables non-uniformly, since one indirect draw covers draws of several
// instances.
//
// Drawing by index, the vertex stage finds the record through the draw
// and hands its slot to the fragment stage, which has no instance index to
// find the draw with. A material shader takes part in that hand-off with
// three macros, which expand to nothing when the template does not draw by
// index:
//   AE_MATERIAL_SLOT_VARYING          a member of the struct the vertex
//                                     stage returns and the fragment stage
//                                     takes;
//   ae_material_vertex(draw, output)  at the top of the vertex stage, with
//                                     its DrawData (include/per_draw.hlsli)
//                                     and the struct it returns;
//   ae_material_fragment(input)       at the top of the fragment stage,
//                                     with the struct it takes.
//
// The view, the lights and the draw's matrices come from the other
// headers, as for the built-in materials: include/per_frame.hlsli
// (group 0), include/lights.hlsli, include/per_draw.hlsli (group 1, the
// draw index in the push constants).
#ifndef AE_PER_MATERIAL_HLSLI
#define AE_PER_MATERIAL_HLSLI

#include "include/bindings.hlsli"

#ifndef AE_MATERIAL_SET
#define AE_MATERIAL_SET 2
#endif

#ifdef AE_MATERIAL_BY_INDEX
#include "include/bindless.hlsli"
#include "include/per_draw.hlsli"

struct AeMaterialRecord
{
#ifdef AE_MATERIAL_PARAMS
    AE_MATERIAL_PARAMS
#endif
    // A texture (even) and a sampler (odd) index of the bindless tables per
    // texture slot, in slot order.
    uint4 ae_texture_words[AE_MATERIAL_TEXTURE_WORDS];
};

[[vk::binding(BINDING_MATERIAL_RECORDS, AE_MATERIAL_SET)]] StructuredBuffer<AeMaterialRecord> ae_material_records;

// The draw's slot in the record table, which ae_material_vertex or
// ae_material_fragment sets before anything reads the record.
static uint ae_material_slot;

#define AE_MATERIAL_SLOT_VARYING \
    [[vk::location(BINDING_MATERIAL_SLOT_LOCATION)]] nointerpolation uint ae_material_slot_varying : AE_MATERIAL_SLOT;
#define ae_material_vertex(draw, output) \
    ae_material_slot = draw_material_slot(draw); \
    (output).ae_material_slot_varying = ae_material_slot
#define ae_material_fragment(input) ae_material_slot = (input).ae_material_slot_varying

uint ae_material_texture_word(uint index)
{
    return ae_material_records[ae_material_slot].ae_texture_words[index / 4u][index % 4u];
}

#define material_param(name) (ae_material_records[ae_material_slot].name)
#define material_texture_2d(name) \
    bindless_textures_2d[NonUniformResourceIndex(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name))]
#define material_texture_cube(name) \
    bindless_textures_cube[NonUniformResourceIndex(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name))]
#define material_sampler(name) \
    bindless_samplers[NonUniformResourceIndex(ae_material_texture_word(2u * AE_MATERIAL_TEXTURE_##name + 1u))]
#else
#ifdef AE_MATERIAL_PARAMS
struct AeMaterialParams
{
    AE_MATERIAL_PARAMS
};

[[vk::binding(BINDING_MATERIAL_PARAMS, AE_MATERIAL_SET)]] ConstantBuffer<AeMaterialParams> ae_material_params;
#endif

#ifdef AE_MATERIAL_TEXTURES
AE_MATERIAL_TEXTURES
#endif

#define AE_MATERIAL_SLOT_VARYING
#define ae_material_vertex(draw, output)
#define ae_material_fragment(input)

#define material_param(name) (ae_material_params.name)
#define material_texture_2d(name) ae_texture_##name
#define material_texture_cube(name) ae_texture_##name
#define material_sampler(name) ae_sampler_##name
#endif

#endif // AE_PER_MATERIAL_HLSLI
