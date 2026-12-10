// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The eye material (rendering_engine/materials/eye_material.hpp), shaded by
// the eye shading model (include/eye_shading.hlsli): the iris its colour
// times the iris map, rescaled from the map's pupil to the instance's,
// where IRIS_MAP is set (else lightening from its rim toward the pupil),
// and the sclera its colour times the sclera map by longitude and latitude
// about the eye's axis where SCLERA_MAP is set.

#define AE_OBJECT_FRAME
#ifndef USE_CLEARCOAT
#define USE_CLEARCOAT
#endif
#ifndef USE_SUBSURFACE
#define USE_SUBSURFACE
#endif

#include "include/material_graph.hlsli"
#include "include/eye_shading.hlsli"

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

ae_fragment_output ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) AE_FRAGMENT_TARGET
{
    ae_material_fragment(input);
    float4 iris = material_param(iris);
    float4 irisDetail = material_param(iris_detail);
    float4 sclera = material_param(sclera);
    eye_fragment f = eye_fragment_of(input);

    float pupil = iris.a;
    float mapPupil = irisDetail.w;
    float mapDistance = eye_iris_map_distance(f, pupil, mapPupil);
    float3 irisColor = iris.rgb;
#ifdef IRIS_MAP
    float2 radial = f.irisDistance > 1e-5 ? f.irisPoint / f.irisDistance : float2(0.0, 0.0);
    float2 irisUv = 0.5 + 0.5 * radial * mapDistance;
    irisColor *= material_texture_2d(iris_map).Sample(material_sampler(iris_map), irisUv).rgb;
#else
    // Without a map, the iris lightens from its rim toward the collarette
    // around the pupil.
    irisColor *= lerp(1.35, 0.75, saturate((mapDistance - mapPupil) / max(1.0 - mapPupil, 1e-4)));
#endif

    float3 scleraColor = sclera.rgb;
#ifdef SCLERA_MAP
    float2 scleraUv =
        float2(atan2(f.direction.z, f.direction.y) / (2.0 * PI) + 0.5, acos(clamp(f.direction.x, -1.0, 1.0)) / PI);
    scleraColor *= material_texture_2d(sclera_map).Sample(material_sampler(sclera_map), scleraUv).rgb;
#endif

    return eye_shade(input,
                     front_facing,
                     f,
                     eye_iris_albedo(f, irisColor, pupil),
                     eye_sclera_albedo(f, scleraColor),
                     sclera.a,
                     ((float3)(0.0)),
                     1.0);
}
