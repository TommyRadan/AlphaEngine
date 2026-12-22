// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Draws one emitter's particles over the scene colour
// (rendering_engine/particles/particle_system.hpp): one instance per
// entry the view's cull kept (in back-to-front order for a sorted
// emitter), each a quad facing the camera, stretched along its velocity,
// or a strip segment to the particle spawned after it, or, built with
// PARTICLE_MESH, a copy of the emitter's mesh. Its colour and size follow
// the emitter's curves over the particle's life; a lit emitter is shaded
// once per particle (per vertex for a mesh) by the view's ambient light,
// its directional lights and the point and spot lights of its light
// cluster. The fragment stage fades the particle out where it nears the
// scene's depth (soft particles), tests that depth itself (the pass has
// no depth attachment, so it can sample the depth), and tints by the
// emitter's texture, a flipbook frame of it, or a soft dot. The particle is
// seen through the air of the atmosphere (include/aerial_perspective.hlsli).

#include "include/aerial_perspective.hlsli"
#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/light_clusters.hlsli"
#include "include/lights.hlsli"
#include "include/particles.hlsli"
#include "include/per_frame.hlsli"

[[vk::binding(BINDING_PARTICLE_DRAW_PARTICLES, 1)]] StructuredBuffer<Particle> u_particles;
[[vk::binding(BINDING_PARTICLE_DRAW_EMITTERS, 1)]] StructuredBuffer<Emitter> u_emitters;
[[vk::binding(BINDING_PARTICLE_DRAW_ENTRIES, 1)]] StructuredBuffer<uint2> u_entries;
[[vk::binding(BINDING_PARTICLE_DRAW_CURVES, 1)]] StructuredBuffer<float4> u_curves;
[[vk::binding(BINDING_PARTICLE_DRAW_DEPTH, 1)]] Texture2D sceneDepth;
[[vk::binding(BINDING_PARTICLE_DRAW_DEPTH + BINDING_SAMPLER_OFFSET, 1)]] SamplerState sceneDepth_sampler;
[[vk::binding(BINDING_PARTICLE_DRAW_TEXTURE, 2)]] Texture2D particleTexture;
[[vk::binding(BINDING_PARTICLE_DRAW_TEXTURE + BINDING_SAMPLER_OFFSET, 2)]] SamplerState particleTexture_sampler;

struct ParticleDraw
{
    uint emitter;
};

[[vk::push_constant]] ConstantBuffer<ParticleDraw> u_draw;

struct vertex_input
{
#if defined(PARTICLE_MESH)
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
#endif
    uint vertex : SV_VertexID;
    uint instance : SV_InstanceID;
};

// The vertex stage's output and the fragment stage's input alike, so the
// two sit in the same registers on Direct3D 12.
struct varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : COLOR0;
    // xy the frame's texture coordinate, zw the next frame's.
    [[vk::location(1)]] float4 uv : TEXCOORD0;
    // xy the corner in [-1, 1] (the soft dot's), z the blend to the next
    // frame, w the view depth of the particle.
    [[vk::location(2)]] float4 shape : TEXCOORD1;
    // x the soft fade's distance, y 1 for a texture, 0 for the soft dot,
    // 2 for a mesh, z the blend mode.
    [[vk::location(3)]] nointerpolation float4 info : TEXCOORD2;
    [[vk::location(4)]] float3 world : TEXCOORD3;
};

// The light reaching `position` from the view's lights, for a surface
// facing `normal`, wrapped so a quad, which has no true normal, is lit
// from behind at half strength.
float3 particle_lighting(float3 position, float3 normal)
{
    float3 light = u_lights.ambient.rgb;
    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        DirectionalLight directional = u_lights.directional[i];
        float facing = dot(normal, -directional.direction.xyz) * 0.5 + 0.5;
        light += directional_light_color(i, position) * facing;
    }
    uint2 cluster = light_cluster(position);
    int points = u_lights.counts.y;
    int spots = u_lights.counts.z;
    for (uint k = 0u; k < cluster.y; ++k)
    {
        int index = int(light_cluster_indices[cluster.x + k]);
        if (index >= points + spots)
        {
            continue;
        }
        LocalLight local = local_lights[index];
        float3 to_light = local.position.xyz - position;
        float dist = length(to_light);
        float3 direction = to_light / max(dist, 1e-4);
        float attenuation = index < points ? point_attenuation(local, direction, dist) : spot_attenuation(local, direction, dist);
        float facing = dot(normal, direction) * 0.5 + 0.5;
        light += local_light_color(local, direction, index >= points) * attenuation * facing;
    }
    return light;
}

// The texture coordinates of flipbook frame `frame` of the emitter's
// columns x rows, at the corner `uv` of the quad.
float2 flipbook_uv(Emitter e, float frame, float2 uv)
{
    float columns = max(e.flipbook.x, 1.0);
    float rows = max(e.flipbook.y, 1.0);
    float cell = fmod(frame, columns * rows);
    float column = fmod(cell, columns);
    float row = floor(cell / columns);
    return (float2(column, row) + uv) / float2(columns, rows);
}

varyings vs_main(vertex_input input)
{
    Emitter e = u_emitters[u_draw.emitter];
    uint index = u_entries[e.ring.x + input.instance].y;
    Particle p = u_particles[index];
    uint mode = particle_mode(e);

    // The corner: x and y in [-1, 1].
#if defined(PARTICLE_MESH)
    float2 corner = float2(0.0, 0.0);
#else
    uint id = input.vertex & 3u;
    float2 corner = float2((id & 1u) != 0u ? 1.0 : -1.0, (id & 2u) != 0u ? 1.0 : -1.0);
#endif

    // A ribbon's vertex belongs to the particle at its end of the segment.
    Particle self = p;
    Particle next = p;
    if (mode == PARTICLE_MODE_RIBBON)
    {
        next = u_particles[e.ring.x + particle_next_slot(e, index - e.ring.x)];
        if (corner.x > 0.0)
        {
            self = next;
        }
    }

    float life = particle_life(self);
    float4 color = lerp(e.colorMin, e.colorMax, particle_random(self.seed, 10u)) *
                   particle_curve(u_curves, e.layout.y, life);
    float size = self.size * particle_curve(u_curves, e.layout.y + 1u, life).x;
    float3 centre = particle_world_position(e, self);
    float3 camera = u_frame.cameraPosition.xyz;
    float3 to_camera = normalize(camera - centre);

    float3 position = centre;
    float3 normal = to_camera;
#if defined(PARTICLE_MESH)
    // The mesh, scaled by the size, turned by the rotation about an axis
    // of the particle's own.
    float3 axis = normalize(float3(particle_random(p.seed, 30u), particle_random(p.seed, 31u),
                                   particle_random(p.seed, 32u)) * 2.0 - 1.0 + float3(0.0, 0.0, 1e-3));
    float c = cos(p.rotation);
    float s = sin(p.rotation);
    float3 v = input.position * size;
    float3 rotated = v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
    float3 n = input.normal;
    float3 rotated_normal = n * c + cross(axis, n) * s + axis * dot(axis, n) * (1.0 - c);
    if ((e.info.z & PARTICLE_FLAG_LOCAL) != 0u)
    {
        rotated = mul((float3x3)e.world, rotated);
        rotated_normal = mul((float3x3)e.world, rotated_normal);
    }
    position = centre + rotated;
    normal = normalize(rotated_normal);
#else
    float3 right = float3(u_frame.inverseViewMatrix[0].x, u_frame.inverseViewMatrix[1].x, u_frame.inverseViewMatrix[2].x);
    float3 up = float3(u_frame.inverseViewMatrix[0].y, u_frame.inverseViewMatrix[1].y, u_frame.inverseViewMatrix[2].y);
    if (mode == PARTICLE_MODE_RIBBON)
    {
        // Across the segment, facing the camera, as wide as the particle.
        float3 along = particle_world_position(e, next) - particle_world_position(e, p);
        float3 across = cross(along, to_camera);
        across = dot(across, across) > 1e-12 ? normalize(across) : right;
        position = centre + across * corner.y * size * 0.5;
    }
    else if (mode == PARTICLE_MODE_STRETCHED)
    {
        // Along the velocity as the camera sees it, longer by `stretch`
        // seconds of it.
        float3 velocity = particle_world_velocity(e, self);
        float3 along = velocity - dot(velocity, to_camera) * to_camera;
        float speed = length(along);
        if (speed > 1e-4)
        {
            along /= speed;
            float3 across = cross(to_camera, along);
            position = centre + across * corner.x * size * 0.5 + along * corner.y * (size * 0.5 + speed * e.extents.w * 0.5);
        }
        else
        {
            position = centre + (right * corner.x + up * corner.y) * size * 0.5;
        }
    }
    else
    {
        float c = cos(self.rotation);
        float s = sin(self.rotation);
        float2 turned = float2(corner.x * c - corner.y * s, corner.x * s + corner.y * c);
        position = centre + (right * turned.x + up * turned.y) * size * 0.5;
    }
#endif

    if ((e.info.z & PARTICLE_FLAG_LIT) != 0u)
    {
        color.rgb *= particle_lighting(position, normal);
    }

    // The flipbook's frame: by its frames a second, or over the life.
    float2 quad_uv = float2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
    float frames = max(e.flipbook.x * e.flipbook.y, 1.0);
    float frame = 0.0;
    if (mode != PARTICLE_MODE_RIBBON && frames > 1.0)
    {
        frame = (e.info.z & PARTICLE_FLAG_FLIPBOOK_OVER_LIFE) != 0u ? life * frames : self.positionAge.w * e.flipbook.z;
        if ((e.info.z & PARTICLE_FLAG_FLIPBOOK_RANDOM) != 0u)
        {
            frame += floor(particle_random(self.seed, 11u) * frames);
        }
    }
    if (mode == PARTICLE_MODE_RIBBON)
    {
        // Along the strip by life, across it from edge to edge.
        quad_uv = float2(life, corner.y * 0.5 + 0.5);
    }

    varyings output;
    float4 view_position = mul(u_frame.viewMatrix, float4(position, 1.0));
    output.position = mul(u_frame.projectionMatrix, view_position);
    output.color = color;
    output.uv = float4(flipbook_uv(e, floor(frame), quad_uv), flipbook_uv(e, floor(frame) + 1.0, quad_uv));
    output.shape = float4(corner, frac(frame), -view_position.z);
    float kind = mode == PARTICLE_MODE_MESH ? 2.0 : ((e.info.z & PARTICLE_FLAG_TEXTURED) != 0u ? 1.0 : 0.0);
    output.info = float4(e.timing.w, kind, float((e.info.z >> 20) & 3u), 0.0);
    output.world = position;
    return output;
}

// The view depth of the scene at the fragment.
float scene_view_depth(float4 position)
{
    float depth = sceneDepth.Load(int3(int2(position.xy), 0)).r;
    float2 uv = position.xy * u_frame.viewport.zw;
    return -unproject_point(u_frame.inverseProjectionMatrix, uv_to_ndc(uv), depth).z;
}

float4 ps_main(varyings input) : SV_Target0
{
    float particle_depth = input.shape.w;
    float scene_depth = scene_view_depth(input.position);
    float softness = input.info.x;
    float fade = softness > 0.0 ? saturate((scene_depth - particle_depth) / softness)
                                : (scene_depth > particle_depth ? 1.0 : 0.0);
    if (fade <= 0.0)
    {
        discard;
    }

    float4 color = input.color;
    if (input.info.y == 1.0)
    {
        float4 a = particleTexture.Sample(particleTexture_sampler, input.uv.xy);
        float4 b = particleTexture.Sample(particleTexture_sampler, input.uv.zw);
        color *= lerp(a, b, input.shape.z);
    }
    else if (input.info.y == 0.0)
    {
        float edge = saturate(1.0 - length(input.shape.xy));
        color.a *= edge * edge;
    }

    // Additive (0): the light the particle adds; alpha (1): blended over
    // by its coverage; premultiplied (2): its colour already carries it.
    // The air dims each of them; the light it scatters in front of the
    // particle takes the place, by the particle's coverage, of what the
    // scene behind it already holds, so an additive one adds none.
    uint blend = uint(input.info.z);
    aerial_perspective_sample air = aerial_perspective_at(input.world);
    color.a *= fade;
    if (blend == 0u)
    {
        return float4(color.rgb * air.transmittance * color.a, 0.0);
    }
    if (blend == 2u)
    {
        return float4(color.rgb * air.transmittance * fade + air.inScattering * color.a, color.a);
    }
    return float4(color.rgb * air.transmittance + air.inScattering, color.a);
}
