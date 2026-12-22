// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Draws strand hair (rendering_engine/hair/hair_renderer.hpp): each segment
// between two points of a strand a ribbon of two triangles, expanded in the
// vertex stage across the strand and toward what it is seen from, from
// storage buffers alone, so every backend draws it. A strand narrower than
// a pixel is drawn a pixel wide and covers its share of it. A card is a
// ribbon over a guide, covering the share of it the strands it stands for
// would, thinning toward its edges and its tip.
//
// The hair draws after the sky and the clouds. HAIR_PASS 3 writes the scene
// depth where a ribbon covers at least half of a pixel, and HAIR_PASS 0
// then blends the hair over the scene colour by the share of each pixel it
// covers, tested against that depth without writing it, so a thin strand
// keeps its coverage under temporal AA over the sky as over the scene, and
// the strands behind a strand that covers its pixels stay hidden. The thin
// strands blend in no order among themselves and write no depth, so every
// pass after them that reads the scene depth or the motion vectors takes
// their pixels for the background's: the transparent surfaces and the
// particles draw over them, the temporal upscaler (temporal AA, FSR 2 and
// its reactive mask) reprojects them by the background's motion, so a
// moving strand trails, and the depth of field, the motion blur, the
// volumetric fog and frame generation treat them as what lies behind. It is
// lit through the hair shading model (include/hair_shading.hlsli) by the
// view's ambient and directional lights and its clustered point and spot
// lights, each through its shadow as the lit materials take it, the
// shadowing directional light dimmed by the hair in front of the fragment
// through the deep opacity map and by the other casters through the
// cascades, looked up where its light enters the hair, and is seen through
// the atmosphere's air (include/aerial_perspective.hlsli). HAIR_PASS 1 draws
// its depth alone, into a shadow cascade or the opacity map's front depth,
// facing the light, keeping each pixel by its coverage against a noise that
// turns each frame. HAIR_PASS 2 adds each fragment's coverage into the
// opacity map's four layers that lie at or beyond its depth from that
// front.

#if !defined(HAIR_PASS)
#define HAIR_PASS 0
#endif

#if HAIR_PASS == 3
#define HAIR_GROUP 1
#include "include/bindings.hlsli"
#include "include/per_frame.hlsli"
#elif HAIR_PASS == 0
#define HAIR_GROUP 1
#define HAIR_OPACITY_GROUP 2
#include "include/aerial_perspective.hlsli"
#include "include/bindings.hlsli"
#include "include/coordinates.hlsli"
#include "include/light_clusters.hlsli"
#include "include/lights.hlsli"
#include "include/per_frame.hlsli"
#include "include/shadows.hlsli"
#include "include/hair_shading.hlsli"
#else
#define HAIR_GROUP 0
#define HAIR_OPACITY_GROUP 1
#endif

struct HairDraw
{
    // Passes 1 and 2: the view-projection of the cascade or the opacity map drawn into.
    float4x4 viewProjection;
    // The opacity map's view-projection.
    float4x4 opacityViewProjection;
    // Passes 1 and 2: xyz toward the light the ribbons face; w the target's pixels per unit.
    float4 facing;
    // rgb the fibres' colour, w the roughness.
    float4 colorRoughness;
    // x the cuticle's tilt, y the multiple scattering, z the opacity a fibre adds to the map, w the light's
    // falloff through it.
    float4 shading;
    // The opacity map's four layers' depths beyond its front, in its depth's units.
    float4 layers;
    // xyz toward the shadowing directional light, w its packed index (-1 for none).
    float4 light;
    // x what the points' radii are scaled by into render units, y 1 for cards, z the frame's index, w the opacity
    // map's depth range in render units.
    float4 params;
    // x the points drawn, y 1 while the opacity map holds this hair, z 1 for an orthographic view,
    // w the view's pixels per unit at unit distance (pass 0).
    float4 counts;
    // x the share of a card its strands cover (hair_card_coverage).
    float4 cards;
};

[[vk::binding(0, HAIR_GROUP)]] ConstantBuffer<HairDraw> u_hair;
// xyz each point's position in render space.
[[vk::binding(1, HAIR_GROUP)]] StructuredBuffer<float4> u_points;
// Per point: x its radius (a card's half width), y its share of its strand's length, z 1 for its strand's last
// point, w a hash of its strand in [0, 1).
[[vk::binding(2, HAIR_GROUP)]] StructuredBuffer<float4> u_info;

#if HAIR_PASS == 0 || HAIR_PASS == 2
[[vk::binding(0, HAIR_OPACITY_GROUP)]] Texture2D<float> u_opacity_front;
#endif
#if HAIR_PASS == 0
[[vk::binding(1, HAIR_OPACITY_GROUP)]] Texture2D<float4> u_opacity;
#endif

struct varyings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 world : TEXCOORD0;
    [[vk::location(1)]] float3 tangent : TEXCOORD1;
    // x across the ribbon in [-1, 1], y along the strand in [0, 1], z the share of the ribbon the strand covers.
    [[vk::location(2)]] float3 shape : TEXCOORD2;
    [[vk::location(3)]] nointerpolation float hash : TEXCOORD3;
};

// Each corner of a segment's two triangles: x its end, y its side.
static const uint2 k_corners[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};

varyings vs_main(uint vertex : SV_VertexID)
{
    varyings output = (varyings)0;
    uint segment = vertex / 6u;
    uint2 corner = k_corners[vertex % 6u];
    uint count = uint(u_hair.counts.x);
    output.position = float4(0.0, 0.0, 0.0, 1.0);
    if (segment + 1u >= count)
    {
        return output;
    }
    float4 info0 = u_info[segment];
    float4 info1 = u_info[segment + 1u];
    // A segment from a strand's last point to the next strand's first draws nothing.
    if (info0.z > 0.5)
    {
        return output;
    }
    float3 p0 = u_points[segment].xyz;
    float3 p1 = u_points[segment + 1u].xyz;
    float3 along = p1 - p0;
    float3 tangent = dot(along, along) > 1e-12 ? normalize(along) : float3(0.0, 0.0, 1.0);
    float3 position = corner.x == 0u ? p0 : p1;
    float4 info = corner.x == 0u ? info0 : info1;

#if HAIR_PASS == 0 || HAIR_PASS == 3
    float4x4 viewProjection = u_frame.viewProjectionMatrix;
    bool orthographic = u_hair.counts.z > 0.5;
    float3 toward = orthographic ? u_frame.viewMatrix[2].xyz : u_frame.cameraPosition.xyz - position;
    float distance = orthographic ? 1.0 : max(length(toward), 1e-4);
    float pixel = distance / max(u_hair.counts.w, 1e-6);
#else
    float4x4 viewProjection = u_hair.viewProjection;
    float3 toward = u_hair.facing.xyz;
    float pixel = 1.0 / max(u_hair.facing.w, 1e-6);
#endif
    float3 side = cross(tangent, toward);
    if (dot(side, side) < 1e-12)
    {
        side = cross(tangent, abs(tangent.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0));
    }
    side = normalize(side);

    float radius = info.x * u_hair.params.x;
    float halfWidth = max(radius, 0.5 * pixel);
    float across = corner.y == 0u ? -1.0 : 1.0;
    position += side * (across * halfWidth);

    output.position = mul(viewProjection, float4(position, 1.0));
    output.world = position;
    output.tangent = tangent;
    output.shape = float3(across, info.y, saturate(radius / max(halfWidth, 1e-9)));
    output.hash = info.w;
    return output;
}

// Interleaved gradient noise at a pixel, turned by the frame's index.
float hair_noise(float2 pixel, float frame)
{
    float2 p = pixel + 5.588238 * fmod(frame, 64.0);
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

// The share of a pixel of a ribbon the hair covers there.
float hair_coverage(varyings input)
{
    float coverage = input.shape.z;
    if (u_hair.params.y > 0.5)
    {
        // A card: the share its strands cover, thinning toward its edges and, as the strands taper, its tip,
        // each falloff scaled to keep its mean over the card at 1.
        float edge = 1.25 * (1.0 - pow(abs(input.shape.x), 4.0));
        float tip = 1.5 - input.shape.y;
        coverage *= saturate(u_hair.cards.x * edge * tip);
    }
    return coverage;
}

#if HAIR_PASS == 1

void ps_main(varyings input)
{
    if (hair_coverage(input) <= hair_noise(input.position.xy, u_hair.params.z))
    {
        discard;
    }
}

#elif HAIR_PASS == 3

void ps_main(varyings input)
{
    if (hair_coverage(input) < 0.5)
    {
        discard;
    }
}

#elif HAIR_PASS == 2

[[vk::location(0)]] float4 ps_main(varyings input) : SV_Target0
{
    float front = u_opacity_front.Load(int3(int2(input.position.xy), 0));
    float depth = input.position.z - front;
    float4 inside = float4(depth <= u_hair.layers.x, depth <= u_hair.layers.y, depth <= u_hair.layers.z,
                           depth <= u_hair.layers.w);
    return inside * (hair_coverage(input) * u_hair.shading.z);
}

#else

// The opacity of the hair between the light and `world` in the deep opacity
// map, and how far beyond the hair's front, toward the light, `world` lies.
float hair_opacity(float3 world, out float behind)
{
    behind = 0.0;
    if (u_hair.counts.y < 0.5)
    {
        return 0.0;
    }
    float4 clip = mul(u_hair.opacityViewProjection, float4(world, 1.0));
    float3 ndc = clip.xyz / clip.w;
    float2 uv = ndc_to_uv(ndc.xy);
    if (any(uv < 0.0) || any(uv > 1.0) || ndc.z < 0.0 || ndc.z > 1.0)
    {
        return 0.0;
    }
    uint width;
    uint height;
    u_opacity.GetDimensions(width, height);
    int2 texel = min(int2(uv * float2(width, height)), int2(width, height) - 1);
    float front = u_opacity_front.Load(int3(texel, 0));
    if (front >= 1.0)
    {
        return 0.0;
    }
    float4 layers = u_opacity.Load(int3(texel, 0));
    float4 bounds = u_hair.layers;
    // Half a layer before the fragment, so a strand does not shadow itself.
    float depth = ndc.z - front - 0.5 * bounds.x;
    behind = max(ndc.z - front, 0.0) * u_hair.params.w;
    if (depth <= 0.0)
    {
        return 0.0;
    }
    if (depth < bounds.x)
    {
        return layers.x * depth / bounds.x;
    }
    if (depth < bounds.y)
    {
        return lerp(layers.x, layers.y, (depth - bounds.x) / (bounds.y - bounds.x));
    }
    if (depth < bounds.z)
    {
        return lerp(layers.y, layers.z, (depth - bounds.y) / (bounds.z - bounds.y));
    }
    if (depth < bounds.w)
    {
        return lerp(layers.z, layers.w, (depth - bounds.z) / (bounds.w - bounds.z));
    }
    return layers.w;
}

[[vk::location(0)]] float4 ps_main(varyings input) : SV_Target0
{
    float coverage = hair_coverage(input);
    if (coverage < 1.0 / 255.0)
    {
        discard;
    }
    HairShading hair;
    hair.color = u_hair.colorRoughness.rgb;
    hair.roughness = u_hair.colorRoughness.w;
    hair.cuticleTilt = u_hair.shading.x;
    hair.multipleScattering = u_hair.shading.y;

    float3 world = input.world;
    float3 T = normalize(input.tangent);
    // Toward the eye, or along the view in an orthographic one, as the vertex stage faces the ribbons.
    float3 V = u_hair.counts.z > 0.5 ? normalize(u_frame.viewMatrix[2].xyz)
                                     : normalize(u_frame.cameraPosition.xyz - world);
    int shadowing = int(u_hair.light.w);

    float behind;
    float transmittance = exp(-hair_opacity(world, behind) * u_hair.shading.w);
    // Deep in the hair less of the sky reaches a fibre too, though the sky lights it from every side.
    float3 color = u_lights.ambient.rgb * hair_ambient_albedo(hair, dot(T, V)) * (0.5 + 0.5 * transmittance);

    for (int i = 0; i < u_lights.counts.x; ++i)
    {
        float3 L = -normalize(u_lights.directional[i].direction.xyz);
        float3 light = directional_light_color(i, world);
        if (i == shadowing)
        {
            // The other casters' shadow where the light enters the hair, which the hair's own depth in the
            // cascades does not darken; the hair's own through the opacity map.
            float3 entry = world + u_hair.light.xyz * behind;
            light *= directional_shadow(entry, i, L, L) * directional_shadow_transmittance(entry, i) * transmittance;
        }
        else
        {
            light *= directional_shadow(world, i, L, L) * directional_shadow_transmittance(world, i);
        }
        color += hair_scattering(hair, T, V, L) * light;
    }

    uint2 cluster = light_cluster(world);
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
        float3 toLight = local.position.xyz - world;
        float dist = length(toLight);
        float3 L = toLight / max(dist, 1e-4);
        bool spot = index >= points;
        float attenuation = spot ? spot_attenuation(local, L, dist) : point_attenuation(local, L, dist);
        if (attenuation <= 0.0)
        {
            continue;
        }
        float shadow = spot ? spot_shadow(world, index - points, L, L) : point_shadow(world, index, L, L);
        color += hair_scattering(hair, T, V, L) * local_light_color(local, L, spot) * (attenuation * shadow);
    }
    return float4(apply_aerial_perspective(color, world), coverage);
}

#endif
