// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The animated instance material
// (rendering_engine/materials/animated_instance_material.hpp): a skinned
// mesh posed in the vertex stage from an animation texture
// (assets/animation_texture.hpp), each instance by the clip its record
// plays (rendering_engine::instance_animation), and lit as the standard
// material lights its surfaces through include/material_graph.hlsli, its
// albedo map tinted by color and by the instance's tint.
//
// Each clip of an instance's record is its first row of the texture, its
// rows (negative for a clip that holds its last frame), the rows a second
// of the animation time plays and its frame at animation time 0; the row it is at
// is found from the material's animation time (animation.x) as
// rendering_engine::instance_clip_row finds it, and the pose blended
// linearly between that row and the next. An instance blending toward its
// second clip (the w of its box's minimum) blends the two poses by it.
//
// A palette texture holds each frame's joint palette, three texels a joint
// (the rows of its 3x4 matrix), and each vertex is skinned by its four
// joints, its normal and tangent turned with it. A vertex texture
// (ANIMATION_VERTICES) holds each vertex already skinned, its position and
// normal, at its index in the draw's geometry, less the draw's vertex base
// (the w of the box's maximum) where the device's vertex index counts it.
// The texture is read texel by texel (Load), with no sampler, in the vertex
// stage alone. The shadow caster (AE_SHADOW_CASTER) poses its vertices
// alike. A variant without INSTANCED, which no animated draw uses, draws
// the mesh as its records hold it.

#define AE_VERTEX_DEFORMATION
#define AE_VERTEX_JOINTS
#define AE_INSTANCE_ANIMATION

#include "include/material_graph.hlsli"

// The row of the animation texture clip is at when the animation time is
// time: its first row plus its frame position, wrapped into a looping clip
// or clamped to it (rendering_engine::instance_clip_row).
float animated_clip_row(float4 clip, float time)
{
    float last = abs(clip.y) - 1.0;
    float frame = time * clip.z + clip.w;
    if (clip.y > 0.0 && last > 0.0)
    {
        frame -= last * floor(frame / last);
    }
    return clip.x + clamp(frame, 0.0, max(last, 0.0));
}

float4 animation_texel(uint x, uint y)
{
    return material_texture_2d(animation_map).Load(int3(int(x), int(y), 0));
}

// The two rows around clip's position at time, and how far between them it
// is.
void animated_clip_rows(float4 clip, float time, out uint first, out uint second, out float between)
{
    float row = animated_clip_row(clip, time);
    float last_row = clip.x + max(abs(clip.y) - 1.0, 0.0);
    float base = floor(row);
    first = uint(base);
    second = uint(min(base + 1.0, last_row));
    between = row - base;
}

#ifdef ANIMATION_VERTICES

// Vertex vertex's position (xyz) of clip at time, and its normal.
void clip_vertex(float4 clip, float time, uint vertex, out float3 position, out float3 normal)
{
    uint first;
    uint second;
    float between;
    animated_clip_rows(clip, time, first, second, between);
    position = lerp(animation_texel(vertex * 2u, first).xyz, animation_texel(vertex * 2u, second).xyz, between);
    normal = lerp(animation_texel(vertex * 2u + 1u, first).xyz, animation_texel(vertex * 2u + 1u, second).xyz, between);
}

#else

// Palette entry joint of clip at time, the rows of its 3x4 matrix.
float3x4 clip_joint(float4 clip, float time, uint joint)
{
    uint first;
    uint second;
    float between;
    animated_clip_rows(clip, time, first, second, between);
    uint x = joint * 3u;
    float3x4 a = float3x4(animation_texel(x, first), animation_texel(x + 1u, first), animation_texel(x + 2u, first));
    float3x4 b = float3x4(animation_texel(x, second), animation_texel(x + 1u, second), animation_texel(x + 2u, second));
    return lerp(a, b, between);
}

#ifdef INSTANCED
// Palette entry joint of the instance's pose: its clip's, blended toward its
// second clip's.
float3x4 instance_joint(vertex_input input, float time, uint joint)
{
    float3x4 pose = clip_joint(input.instanceClip, time, joint);
    float blend = input.instanceBoundsMin.w;
    if (blend > 0.0)
    {
        pose = lerp(pose, clip_joint(input.instanceBlendClip, time, joint), blend);
    }
    return pose;
}
#endif

#endif

void deform_vertex(vertex_input input,
                   inout float3 local_position,
                   inout float3 local_normal,
                   inout float3 local_tangent)
{
#ifdef INSTANCED
    float time = material_param(animation).x;
#ifdef ANIMATION_VERTICES
    uint vertex = input.ae_vertex_id - asuint(input.instanceBoundsMax.w);
    float3 position;
    float3 normal;
    clip_vertex(input.instanceClip, time, vertex, position, normal);
    float blend = input.instanceBoundsMin.w;
    if (blend > 0.0)
    {
        float3 blend_position;
        float3 blend_normal;
        clip_vertex(input.instanceBlendClip, time, vertex, blend_position, blend_normal);
        position = lerp(position, blend_position, blend);
        normal = lerp(normal, blend_normal, blend);
    }
    local_position = position;
    local_normal = normal;
#else
    float3x4 skin = instance_joint(input, time, input.joints.x) * input.weights.x +
                    instance_joint(input, time, input.joints.y) * input.weights.y +
                    instance_joint(input, time, input.joints.z) * input.weights.z +
                    instance_joint(input, time, input.joints.w) * input.weights.w;
    local_position = mul(skin, float4(local_position, 1.0));
    local_normal = mul((float3x3)skin, local_normal);
    local_tangent = mul((float3x3)skin, local_tangent);
#endif
#endif
}

void evaluate_graph_surface(vertex_output input, inout graph_surface surface)
{
    float4 albedo = material_texture_2d(albedo_map).Sample(material_sampler(albedo_map), input.texCoord);
    float4 color = material_param(color);
    surface.opacity = albedo.a * color.a;
#ifndef AE_SHADOW_CASTER
    float4 surface_params = material_param(surface);
    surface.base_color = albedo.rgb * color.rgb * graph_instance_tint(input).rgb;
    surface.roughness = surface_params.x;
    surface.metalness = surface_params.y;
#endif
}

#include "include/material_graph_stages.hlsli"
