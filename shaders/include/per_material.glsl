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
// They are the stable contract: a renderer that holds every instance's
// parameters in one buffer indexed by material, and reaches the textures
// through the bindless tables, redefines them here, and the shaders
// written against them compile unchanged.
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

#endif // AE_PER_MATERIAL_GLSL
