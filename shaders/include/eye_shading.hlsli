// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The eye shading model (rendering_engine/materials/eye_material.hpp), which
// the eye material (materials/eye.hlsl) and the eye material graphs
// (include/eye_graph.hlsli) shade with: one eyeball, a sphere of
// eye_shape.x about its node's origin looking along the node's +X, the
// engine's forward axis, lit as
// the standard material lights its surfaces (include/lit_shading.hlsli)
// with a clear coat, the tear film, over all of it and the sclera
// scattering through its profile.
//
// The vertex stage hands over the node's frame (AE_OBJECT_FRAME), and
// eye_fragment_of works in the eye's own space: over the cornea, the cap of
// the sphere as far out from the axis as the iris, it bends the view ray at
// the sphere's normal by the cornea's index of refraction and follows it to
// the iris plane, eye_shape.z behind the front pole, as
// rendering_engine::eye_refracted_iris_point does on the CPU. The point it
// meets gives the iris's colour and its normal, a bowl sinking toward the
// pupil, which lights the iris with no specular of its own; elsewhere the
// sclera takes its colour and its scattering profile, and the limbus
// blends the two over the limbal ring's width.
//
// The includer defines AE_OBJECT_FRAME, USE_CLEARCOAT and USE_SUBSURFACE
// and declares the eye's parameters (eye_shape, iris, iris_detail, sclera,
// scatter, cornea; rendering_engine::eye_parameter_values) and the
// environment's before it includes this file.
#ifndef AE_EYE_SHADING_HLSLI
#define AE_EYE_SHADING_HLSLI

#include "include/order_independent.hlsli"

// What the eye's geometry makes of a fragment.
struct eye_fragment
{
    // The unit normal of the sphere at the fragment, in the eye's space.
    float3 direction;
    // The sphere's normal and the iris's bowl, in the world.
    float3 geometricNormal;
    float3 irisNormal;
    // Where the bent view ray meets the iris plane, over the iris's radius,
    // and its distance from the axis in the same measure.
    float2 irisPoint;
    float irisDistance;
    // The fragment's distance from the axis over the iris's radius, and
    // whether it lies on the front half of the eyeball.
    float surfaceDistance;
    bool front;
    // The cornea's share of the fragment: 1 well inside the limbus, 0 past it.
    float corneaShare;
};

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

eye_fragment eye_fragment_of(vertex_output input)
{
    float4 shape = material_param(eye_shape);
    float4 irisDetail = material_param(iris_detail);
    float eyeballRadius = shape.x;
    float irisRadius = max(shape.y, 1e-6);
    float irisPlane = shape.x - shape.z;
    float limbusWidth = irisDetail.y;

    eye_fragment f;
    // The fragment on the sphere itself, which the mesh's facets only
    // approach, and the view toward it, in the eye's space.
    float3 n = normalize(eye_object_point(input, input.worldPosition));
    float3 p = n * eyeballRadius;
    float3 viewOrigin = eye_object_point(input, input.cameraPosition);
    float3 incoming = normalize(p - viewOrigin);
    f.direction = n;
    f.geometricNormal = eye_world_normal(input, n);

    // The view ray bent into the cornea, and where it meets the iris plane.
    float cosIncidence = -dot(n, incoming);
    float eta = 1.0 / max(shape.w, 1.0);
    float k = 1.0 - eta * eta * (1.0 - cosIncidence * cosIncidence);
    float3 bent = incoming * eta + n * (eta * cosIncidence - sqrt(max(k, 0.0)));
    bool reachesIris = cosIncidence > 0.0 && bent.x < 0.0 && p.x >= irisPlane;
    float3 irisHit = p + bent * ((irisPlane - p.x) / min(bent.x, -1e-5));
    f.irisPoint = irisHit.yz / irisRadius;
    f.irisDistance = length(f.irisPoint);

    f.surfaceDistance = length(p.yz) / irisRadius;
    f.front = p.x > 0.0;
    f.corneaShare = (reachesIris && f.front)
                        ? 1.0 - smoothstep(1.0 - 0.5 * limbusWidth, 1.0 + 0.5 * limbusWidth, f.surfaceDistance)
                        : 0.0;

    // The iris's bowl, sinking toward the pupil, in the world.
    f.irisNormal = eye_world_normal(input, normalize(float3(1.0, -irisDetail.x * f.irisPoint)));
    return f;
}

// The iris's colour at the fragment, from its unlit colour irisColor: black
// inside the pupil, of radius pupil over the iris's, and darkened toward
// its rim and past it by the limbal ring.
float3 eye_iris_albedo(eye_fragment f, float3 irisColor, float pupil)
{
    float4 irisDetail = material_param(iris_detail);
    float pupilEdge = 0.02;
    float3 albedo = irisColor * smoothstep(pupil - pupilEdge, pupil + pupilEdge, f.irisDistance);
    float ring = smoothstep(1.0 - 2.0 * irisDetail.y, 1.0, f.irisDistance);
    return albedo * (1.0 - irisDetail.z * ring);
}

// The sclera's colour at the fragment, from its unlit colour scleraColor:
// darkened just outside the limbus by the ring.
float3 eye_sclera_albedo(eye_fragment f, float3 scleraColor)
{
    float4 irisDetail = material_param(iris_detail);
    float ring = f.front ? 1.0 - smoothstep(1.0, 1.0 + 1.5 * irisDetail.y, f.surfaceDistance) : 0.0;
    return scleraColor * (1.0 - irisDetail.z * ring);
}

// The distance from the axis, over the iris's radius, at which an iris map
// whose pupil covers mapPupil of its radius shows the fragment's point of
// the iris, the pupil of radius pupil rescaled to the map's.
float eye_iris_map_distance(eye_fragment f, float pupil, float mapPupil)
{
    return f.irisDistance <= pupil
               ? f.irisDistance / max(pupil, 1e-4) * mapPupil
               : lerp(mapPupil, 1.0, saturate((f.irisDistance - pupil) / max(1.0 - pupil, 1e-4)));
}

// The fragment's output: the eye at f shaded with the iris's colour
// irisAlbedo and the sclera's scleraAlbedo and perceptual roughness
// scleraRoughness (each as eye_iris_albedo and eye_sclera_albedo give it),
// glowing by emissive and its ambient occluded by occlusion. Compiled with
// AE_SURFACE_PREPASS it is the depth pre-pass's surface target, the tear
// film's normal and roughness, which the screen-space reflections read;
// WIREFRAME draws the albedo flat.
ae_fragment_output eye_shade(vertex_output input,
                             bool front_facing,
                             eye_fragment f,
                             float3 irisAlbedo,
                             float3 scleraAlbedo,
                             float scleraRoughness,
                             float3 emissive,
                             float occlusion)
{
    float4 scatter = material_param(scatter);
    float4 cornea = material_param(cornea);
    float3 albedo = lerp(scleraAlbedo, irisAlbedo, f.corneaShare);

#ifdef WIREFRAME
    return ae_fragment_result(float4(albedo, 1.0), input.position);
#endif
#ifdef AE_SURFACE_PREPASS
    return surface_target_texel(f.geometricNormal, cornea.x);
#endif

    lit_surface lit;
    lit.albedo = albedo;
    lit.metalness = 0.0;
    lit.roughness = lerp(scleraRoughness, 0.9, f.corneaShare);
    lit.occlusion = occlusion;
    lit.normal = normalize(lerp(f.geometricNormal, f.irisNormal, f.corneaShare));
    lit.emissive = emissive;
    lit.dielectric_f0 = ((float3)(0.04));
    // The iris lies under the cornea, which reflects for it.
    lit.specular_weight = 1.0 - f.corneaShare;
    lit.clearcoat = cornea.y;
    lit.clearcoat_roughness = cornea.x;
    lit.clearcoat_normal = f.geometricNormal;
    lit.sheen_color = ((float3)(0.0));
    lit.sheen_roughness = 0.0;
    lit.anisotropy = 0.0;
    lit.anisotropy_direction = ((float3)(0.0));
    // The sclera scatters; the iris, seen through the cornea, does not.
    bool scleraScatters = f.corneaShare < 0.5;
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

#endif // AE_EYE_SHADING_HLSLI
