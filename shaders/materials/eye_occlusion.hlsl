// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The eye occlusion shell (rendering_engine/materials/eye_material.hpp): a
// shell over the eye drawn as a multiply over it, which darkens the eye
// under the lids and at its corners. The darkening is read off the shell's
// texture coordinates: toward v = 0 and v = 1 (the lids) over occlusion.y
// of its height and toward u = 0 and u = 1 (the corners) over occlusion.z
// of its width, each falling off by the power occlusion.w, the stronger of
// the two taken and scaled by occlusion.x; or, where OCCLUSION_MAP is set,
// the map's red channel scaled by occlusion.x. Unlit: it scales the light
// behind it, written as the multiply blend's source colour.

#include "include/per_material.hlsli"
#include "include/lit_vertex.hlsli"

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

float4 ps_main(vertex_output input) : SV_Target0
{
    ae_material_fragment(input);
    float4 occlusion = material_param(occlusion);
#ifdef OCCLUSION_MAP
    float shade = material_texture_2d(occlusion_map).Sample(material_sampler(occlusion_map), input.texCoord).r;
#else
    float2 uv = saturate(input.texCoord);
    float lid = saturate(1.0 - min(uv.y, 1.0 - uv.y) / occlusion.y);
    float corner = saturate(1.0 - min(uv.x, 1.0 - uv.x) / occlusion.z);
    float shade = pow(max(lid, corner), occlusion.w);
#endif
    float keep = 1.0 - occlusion.x * saturate(shade);
    return float4(keep, keep, keep, 1.0);
}
