// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The eye material (rendering_engine/materials/eye_material.hpp): one
// eyeball, a sphere of eye_shape.x about its node's origin looking along
// the node's +X, the engine's forward axis, lit as the standard material
// lights its surfaces (include/lit_shading.hlsli) with a clear coat, the
// tear film, over all of it and the sclera scattering through its profile.
//
// The vertex stage hands over the node's frame (AE_OBJECT_FRAME), and the
// fragment stage works in the eye's own space: over the cornea, the cap of
// the sphere as far out from the axis as the iris, it bends the view ray at
// the sphere's normal by the cornea's index of refraction and follows it to
// the iris plane, eye_shape.z behind the front pole, as
// rendering_engine::eye_refracted_iris_point does on the CPU. The point it
// meets gives the iris's colour (the pupil black, the iris map rescaled to
// the pupil's size where IRIS_MAP is set, the limbal ring darkening the
// rim) and its normal, a bowl sinking toward the pupil, which lights the
// iris with no specular of its own. Elsewhere the sclera takes its colour
// (times the sclera map by longitude and latitude about the axis where
// SCLERA_MAP is set) and its scattering profile; the limbus blends the two
// over the limbal ring's width.
//
// Compiled with AE_SURFACE_PREPASS the fragment stage writes the depth
// pre-pass's surface target, the tear film's normal and roughness, which
// the screen-space reflections read; WIREFRAME draws the albedo flat.

#define AE_OBJECT_FRAME
#ifndef USE_CLEARCOAT
#define USE_CLEARCOAT
#endif
#ifndef USE_SUBSURFACE
#define USE_SUBSURFACE
#endif

#include "include/material_graph.hlsli"
#include "include/order_independent.hlsli"

vertex_output vs_main(vertex_input input)
{
    return lit_vertex(input);
}

// The world point w in the eye's space: its offset from the frame's origin
// along each axis, over the axis's squared length.
float3 eye_object_point(vertex_output input, float3 w)
{
    float3 d = w - input.objectOrigin;
    return float3(dot(d, input.objectAxisX) / max(dot(input.objectAxisX, input.objectAxisX), 1e-12),
                  dot(d, input.objectAxisY) / max(dot(input.objectAxisY, input.objectAxisY), 1e-12),
                  dot(d, input.objectAxisZ) / max(dot(input.objectAxisZ, input.objectAxisZ), 1e-12));
}

// The world normal of the eye-space normal n: the model matrix's
// inverse-transpose, for a frame whose axes are at right angles.
float3 eye_world_normal(vertex_output input, float3 n)
{
    return normalize(input.objectAxisX * (n.x / max(dot(input.objectAxisX, input.objectAxisX), 1e-12)) +
                     input.objectAxisY * (n.y / max(dot(input.objectAxisY, input.objectAxisY), 1e-12)) +
                     input.objectAxisZ * (n.z / max(dot(input.objectAxisZ, input.objectAxisZ), 1e-12)));
}

ae_fragment_output ps_main(vertex_output input, bool front_facing : SV_IsFrontFace) AE_FRAGMENT_TARGET
{
    ae_material_fragment(input);
    float4 shape = material_param(eye_shape);
    float4 iris = material_param(iris);
    float4 irisDetail = material_param(iris_detail);
    float4 sclera = material_param(sclera);
    float4 scatter = material_param(scatter);
    float4 cornea = material_param(cornea);
    float eyeballRadius = shape.x;
    float irisRadius = max(shape.y, 1e-6);
    float irisPlane = shape.x - shape.z;
    float limbusWidth = irisDetail.y;

    // The fragment on the sphere itself, which the mesh's facets only
    // approach, and the view toward it, in the eye's space.
    float3 n = normalize(eye_object_point(input, input.worldPosition));
    float3 p = n * eyeballRadius;
    float3 viewOrigin = eye_object_point(input, input.cameraPosition);
    float3 incoming = normalize(p - viewOrigin);
    float3 geometricNormal = eye_world_normal(input, n);

    // The view ray bent into the cornea, and where it meets the iris plane.
    float cosIncidence = -dot(n, incoming);
    float eta = 1.0 / max(shape.w, 1.0);
    float k = 1.0 - eta * eta * (1.0 - cosIncidence * cosIncidence);
    float3 bent = incoming * eta + n * (eta * cosIncidence - sqrt(max(k, 0.0)));
    bool reachesIris = cosIncidence > 0.0 && bent.x < 0.0 && p.x >= irisPlane;
    float3 irisHit = p + bent * ((irisPlane - p.x) / min(bent.x, -1e-5));
    float2 irisPoint = irisHit.yz / irisRadius;
    float irisDistance = length(irisPoint);

    // The cornea's share of the fragment: 1 well inside the limbus, 0 past
    // it, over the limbal ring's width.
    float surfaceDistance = length(p.yz) / irisRadius;
    float corneaShare =
        (reachesIris && p.x > 0.0) ? 1.0 - smoothstep(1.0 - 0.5 * limbusWidth, 1.0 + 0.5 * limbusWidth, surfaceDistance)
                                   : 0.0;

    // The iris at the point the ray meets: the pupil black, the rest its
    // colour, rescaled from the map's pupil to the instance's, the limbal
    // ring darkening its rim and what lies past it.
    float pupil = iris.a;
    float mapPupil = irisDetail.w;
    float mapDistance = irisDistance <= pupil ? irisDistance / max(pupil, 1e-4) * mapPupil
                                              : lerp(mapPupil, 1.0, saturate((irisDistance - pupil) / max(1.0 - pupil, 1e-4)));
    float2 radial = irisDistance > 1e-5 ? irisPoint / irisDistance : float2(0.0, 0.0);
    float3 irisAlbedo = iris.rgb;
#ifdef IRIS_MAP
    float2 irisUv = 0.5 + 0.5 * radial * mapDistance;
    irisAlbedo *= material_texture_2d(iris_map).Sample(material_sampler(iris_map), irisUv).rgb;
#else
    // Without a map, the iris lightens from its rim toward the collarette
    // around the pupil.
    irisAlbedo *= lerp(1.35, 0.75, saturate((mapDistance - mapPupil) / max(1.0 - mapPupil, 1e-4)));
#endif
    float pupilEdge = 0.02;
    irisAlbedo *= smoothstep(pupil - pupilEdge, pupil + pupilEdge, irisDistance);
    float ring = smoothstep(1.0 - 2.0 * limbusWidth, 1.0, irisDistance);
    irisAlbedo *= 1.0 - irisDetail.z * ring;

    // The iris's bowl, sinking toward the pupil, in the world.
    float3 irisNormal = eye_world_normal(input, normalize(float3(1.0, -irisDetail.x * irisPoint)));

    // The sclera, its map read by longitude and latitude about the axis,
    // darkened just outside the limbus by the ring.
    float3 scleraAlbedo = sclera.rgb;
#ifdef SCLERA_MAP
    float2 scleraUv = float2(atan2(n.z, n.y) / (2.0 * PI) + 0.5, acos(clamp(n.x, -1.0, 1.0)) / PI);
    scleraAlbedo *= material_texture_2d(sclera_map).Sample(material_sampler(sclera_map), scleraUv).rgb;
#endif
    if (p.x > 0.0)
    {
        scleraAlbedo *= 1.0 - irisDetail.z * (1.0 - smoothstep(1.0, 1.0 + 1.5 * limbusWidth, surfaceDistance));
    }

    float3 albedo = lerp(scleraAlbedo, irisAlbedo, corneaShare);
    float3 baseNormal = normalize(lerp(geometricNormal, irisNormal, corneaShare));
    float baseRoughness = lerp(sclera.a, 0.9, corneaShare);

#ifdef WIREFRAME
    return ae_fragment_result(float4(albedo, 1.0), input.position);
#endif
#ifdef AE_SURFACE_PREPASS
    // The depth pre-pass's surface target: what the screen-space
    // reflections see is the tear film.
    return surface_target_texel(geometricNormal, cornea.x);
#endif

    lit_surface lit;
    lit.albedo = albedo;
    lit.metalness = 0.0;
    lit.roughness = baseRoughness;
    lit.occlusion = 1.0;
    lit.normal = baseNormal;
    lit.emissive = ((float3)(0.0));
    lit.dielectric_f0 = ((float3)(0.04));
    // The iris lies under the cornea, which reflects for it.
    lit.specular_weight = 1.0 - corneaShare;
    lit.clearcoat = cornea.y;
    lit.clearcoat_roughness = cornea.x;
    lit.clearcoat_normal = geometricNormal;
    lit.sheen_color = ((float3)(0.0));
    lit.sheen_roughness = 0.0;
    lit.anisotropy = 0.0;
    lit.anisotropy_direction = ((float3)(0.0));
    // The sclera scatters; the iris, seen through the cornea, does not.
    bool scleraScatters = corneaShare < 0.5;
    lit.subsurface_color = scatter.rgb;
    lit.subsurface_radius = scleraScatters ? scatter.a : 0.0;
    lit.subsurface_profile = scleraScatters ? cornea.z : 0.0;
    lit.ior = 1.5;
    lit.transmission = 0.0;
    lit.thickness = 0.0;
    lit.attenuation_color = ((float3)(1.0));
    lit.inverse_attenuation_distance = 0.0;
    lit.diffuse_transmission = 0.0;
    lit.diffuse_transmission_color = ((float3)(1.0));

    float4 environment = material_param(environment);
    float3 color = shade_lit_surface(lit, input, front_facing, environment.x > 0.5, environment.y);
    return subsurface_output(color, 1.0, input.position.xy, lit.subsurface_profile);
}
