// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The foliage material (rendering_engine/foliage/foliage_material.hpp): a
// plant's albedo map, cut out below its alpha by the alpha_cutoff of
// foliage.z, tinted by color and by each plant's own tint, lit as the
// standard material lights its surfaces through include/material_graph.hlsli,
// and swaying in the wind.
//
// The wind moves each vertex in the world (AE_VERTEX_DISPLACEMENT, which
// the lit vertex stage and the shadow caster both run, so a plant's shadow
// sways with it): along the wind's direction (wind.xy) by up to wind.z
// metres at the plant's top, foliage.x metres up its mesh, and by its
// square towards the ground, so the root stays put, at wind.w sways a
// second, each plant at a phase of its own from where it stands, with a
// flutter of foliage.y metres across the wind faster than the sway. A
// plant scaled up sways the further, and every vertex sinks as it leans,
// so the plant bends rather than stretches.
//
// While the scene has a wind (include/wind.hlsli) it takes the place of the
// material's: a plant leans the way it blows at the plant's top and sways and
// flutters by the material's amounts times the wind's speed over
// FOLIAGE_WIND_SPEED, FOLIAGE_WIND_MOST times at most, so gusts run over a
// field and a zone's lee stays still. The material's own direction then
// does not count; its strength, frequency and flutter say how the plant
// gives.
//
// With FOLIAGE_BILLBOARD (a plant's impostor) the mesh is a card standing
// in its X-Z plane, its foot at the origin: each vertex is placed again
// where the plant stands, its X along the horizontal that crosses the line
// to the camera and its Z up the plant's up, both at the plant's scale, and
// its normal tipped from the camera towards the sky, before the wind moves
// it.

#define AE_VERTEX_DISPLACEMENT

#include "include/material_graph.hlsli"

// The speed of a scene's wind, in metres per second, that sways a plant as
// far as its material says, and how many times as far a faster one can.
#define FOLIAGE_WIND_SPEED 5.0
#define FOLIAGE_WIND_MOST 3.0

void displace_vertex(inout float3 world_position,
                     inout float3 world_normal,
                     float3 local_position,
                     float4x4 model_matrix,
                     float3 camera_position)
{
    float4 wind = material_param(wind);
    float4 foliage = material_param(foliage);
    // Where the plant stands, and how far it is scaled up: the model
    // matrix's translation and the length of its up axis.
    float3 origin = float3(model_matrix[0].w, model_matrix[1].w, model_matrix[2].w);
    float3 up_axis = float3(model_matrix[0].z, model_matrix[1].z, model_matrix[2].z);
    float scale = length(up_axis);
    float height = max(foliage.x, 1e-3);

#ifdef FOLIAGE_BILLBOARD
    float3 up = up_axis / max(scale, 1e-6);
    float3 to_camera = camera_position - origin;
    float3 facing = to_camera - up * dot(to_camera, up);
    facing = dot(facing, facing) > 1e-8 ? normalize(facing) : float3(0.0, -1.0, 0.0);
    float3 right = cross(up, facing);
    world_position = origin + (right * local_position.x + up * local_position.z) * scale;
    world_normal = normalize(facing + up * 0.5);
#endif
    float bend = saturate(local_position.z / height);
    bend *= bend;

    float phase = dot(origin.xy, float2(0.371, 0.613));
    float cycle = graph_time() * wind.w * 6.2831853 + phase;
    // A lean with the wind that never quite lets go, and a quicker flutter
    // across it, which differs from one blade or leaf to the next.
    float lean = wind.z * (0.6 + 0.4 * sin(cycle) + 0.15 * sin(cycle * 2.3 + 1.7));
    float flutter = foliage.y * sin(cycle * 3.7 + dot(local_position, float3(5.1, 4.3, 2.9)));
    float2 along = wind.xy;
    if (graph_wind_active())
    {
        float2 blowing = graph_wind(origin + float3(0.0, 0.0, height * scale)).xy;
        float speed = length(blowing);
        float give = min(speed / FOLIAGE_WIND_SPEED, FOLIAGE_WIND_MOST);
        along = speed > 1e-4 ? blowing / speed : float2(1.0, 0.0);
        lean *= give;
        flutter *= give;
    }
    float2 across = float2(-along.y, along.x);
    float2 offset = (along * lean + across * flutter) * (bend * scale);
    world_position.xy += offset;
    world_position.z -= dot(offset, offset) / (2.0 * height * max(scale, 1e-3));
}

void evaluate_graph_surface(vertex_output input, inout graph_surface surface)
{
    float4 albedo = material_texture_2d(albedo_map).Sample(material_sampler(albedo_map), input.texCoord);
    float4 foliage = material_param(foliage);
    surface.opacity = albedo.a;
    surface.alpha_cutoff = foliage.z;
#ifndef AE_SHADOW_CASTER
    surface.base_color = albedo.rgb * material_param(color).rgb * graph_instance_tint(input).rgb;
    surface.roughness = foliage.w;
#endif
}

#include "include/material_graph_stages.hlsli"
