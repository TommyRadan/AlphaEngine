// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The reference path tracer (rendering_engine/passes/path_tracer_pass.hpp),
// through the scene's software bounding volume hierarchy
// (rendering_engine/lighting/path_tracing_scene.hpp, walked as
// passes/lightmap_bake.hlsl walks the baker's).
//
// One invocation per pixel traces a run of paths from the camera, each
// through a random point of its pixel. At every surface a path meets it
// picks up the surface's emission and the direct light of every light of
// the scene (include/traced_lights.hlsli), each tested with a shadow ray,
// through the surface's scattering (include/path_tracing_brdf.hlsli); it
// then leaves along a direction sampled from that scattering, its
// throughput times the sample's weight. The scene's lights are points,
// directions and analytic shapes that no ray meets, so they are reached by
// sampling them alone and an emissive surface by meeting it alone: each
// light is counted once. A path that meets nothing ends in the sky, the
// environment's cube where the scene has one (sky.w is 1), else the
// scene's ambient light. Past the third bounce a path is ended at random by
// Russian roulette, its survivors weighted up to keep the estimate
// unbiased. Each path's random numbers come from the seed, the pixel and
// the sample's index, so the same seed traces the same image.
//
// Every pixel's paths are added to its sum, its fourth channel the count,
// which passes/path_trace_resolve.hlsl divides into the scene colour.
//
// With PATH_TRACE_RAY_QUERY the rays walk the hardware ray-tracing scene
// instead (rendering_engine/lighting/ray_tracing_scene.hpp) through inline
// ray queries: a hit's normal is its geometry's triangle normal placed by
// its instance's normal matrix, as passes/dynamic_irradiance.hlsl finds it,
// and its material the record of its instance. Everything else is the
// same, so both traversals trace the same image.
//
// With PATH_TRACE_MAPS each hit also reads its standard material's maps
// through the bindless tables (include/bindless.hlsli), at the base level:
// the albedo, the packed occlusion-roughness-metalness map or the
// metalness and roughness maps, the emissive map and the tangent-space
// normal map, which turns the hit's normal through the frame the
// triangle's texture coordinates span. A triangle's texture coordinates
// and frame are four float4s at u_texcoords (rendering_engine::
// path_tracing_texcoord), at its index in the hierarchy's order, or for
// the hardware scene at its geometry's first triangle plus its primitive,
// its frame there in object space.
//
// With PATH_TRACE_MAP_ARRAY as well the maps are read from the texture
// array they were resampled into (rendering_engine::path_tracing_map_array)
// in place of the bindless tables: a record names each map's layer and its
// wrap modes (rendering_engine::path_tracing_wrap_word), and the hit's
// texture coordinates are wrapped as those name
// (rendering_engine::path_tracing_wrap_coordinate is the CPU twin) before
// the layer, drawn through the map's own sampling, is read at the nearest
// texel, so wrapped coordinates meet without a seam.

#include "include/bindings.hlsli"
#if defined(PATH_TRACE_MAPS) && !defined(PATH_TRACE_MAP_ARRAY)
#include "include/bindless.hlsli"
#endif
#include "include/path_tracing_brdf.hlsli"
#include "include/ray_tracing_masks.hlsli"
#include "include/traced_lights.hlsli"

struct Params
{
    float4x4 inverseViewProjection;
    uint width;
    uint height;
    uint sampleBase;
    uint samplesPerFrame;
    uint seed;
    uint bounces;
    uint lightCount;
    uint nodeCount;
    float4 sky;
    float4 ray;
};

struct Triangle
{
    float4 a;
    float4 b;
    float4 c;
};

struct Node
{
    float3 boundsMin;
    uint first;
    float3 boundsMax;
    uint count;
};

struct Material
{
    float4 baseColorMetalness;
    float4 dielectricF0Roughness;
    float4 emissionSpecularWeight;
    float4 sheenColorRoughness;
    float4 clearcoatTransmission;
    // The maps' texture and sampler slots in turn (albedo, normal,
    // metalness, roughness, emissive), then which are bound.
    uint4 maps0;
    uint4 maps1;
    uint4 maps2;
};

// The bits of a record's flags word (rendering_engine::path_tracing_map_bit).
static const uint MAP_ALBEDO = 0u;
static const uint MAP_NORMAL = 1u;
static const uint MAP_METALNESS = 2u;
static const uint MAP_ROUGHNESS = 3u;
static const uint MAP_EMISSIVE = 4u;
static const uint MAP_ORM_BIT = 1u << 5u;

static const uint STACK_SIZE = 64u;

[[vk::binding(0, 0)]] ConstantBuffer<Params> u_params;
#ifdef PATH_TRACE_RAY_QUERY
struct Surface
{
    float4 normalRow0;
    float4 normalRow1;
    float4 normalRow2;
    float3 albedo;
    uint firstTriangle;
    float3 emission;
    uint reflectance;
};

[[vk::binding(1, 0)]] StructuredBuffer<Surface> u_surfaces;
[[vk::binding(2, 0)]] StructuredBuffer<float4> u_normals;
[[vk::binding(3, 0)]] StructuredBuffer<Material> u_materials;
[[vk::binding(7, 0)]] RaytracingAccelerationStructure u_scene;
#else
[[vk::binding(1, 0)]] StructuredBuffer<Triangle> u_triangles;
[[vk::binding(2, 0)]] StructuredBuffer<Node> u_nodes;
[[vk::binding(3, 0)]] StructuredBuffer<Material> u_materials;
#endif
[[vk::binding(4, 0)]] StructuredBuffer<TracedLight> u_lights;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> u_accumulation;
[[vk::binding(6, 0)]] TextureCube u_sky;
[[vk::binding(6 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState u_sky_sampler;
#ifdef PATH_TRACE_MAPS
[[vk::binding(8, 0)]] StructuredBuffer<float4> u_texcoords;
#endif
#ifdef PATH_TRACE_MAP_ARRAY
[[vk::binding(9, 0)]] Texture2DArray u_map_array;
[[vk::binding(9 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState u_map_array_sampler;
#endif

float3 sky_radiance(float3 direction)
{
    if (u_params.sky.w > 0.5)
    {
        return u_sky.SampleLevel(u_sky_sampler, direction, 0.0).rgb;
    }
    return u_params.sky.xyz;
}

// What a ray meets: how far along it, the surface's unit normal, its
// material's record, and with the maps the texture coordinates at the hit
// and the world-space directions u and v grow along there (zero where the
// triangle has none).
struct Hit
{
    float distance;
    float3 normal;
    uint material;
    float2 uv;
    float3 tangent;
    float3 bitangent;
};

void clear_hit(out Hit hit)
{
    hit.distance = 0.0;
    hit.normal = float3(0.0, 0.0, 1.0);
    hit.material = 0u;
    hit.uv = float2(0.0, 0.0);
    hit.tangent = float3(0.0, 0.0, 0.0);
    hit.bitangent = float3(0.0, 0.0, 0.0);
}

#ifdef PATH_TRACE_MAPS
// The texture coordinates at barycentrics @p barycentric of the triangle
// whose record is at @p slot, and its frame's directions as stored.
float2 texcoord_at(uint slot, float2 barycentric, out float3 tangent, out float3 bitangent)
{
    uint at = slot * 4u;
    float4 uvAB = u_texcoords[at];
    float2 uvC = u_texcoords[at + 1u].xy;
    tangent = u_texcoords[at + 2u].xyz;
    bitangent = u_texcoords[at + 3u].xyz;
    return uvAB.xy * (1.0 - barycentric.x - barycentric.y) + uvAB.zw * barycentric.x + uvC * barycentric.y;
}
#endif

#ifdef PATH_TRACE_RAY_QUERY
bool find_hit(float3 origin, float3 direction, out Hit hit)
{
    clear_hit(hit);
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = 1e30;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_EVERY, ray);
    while (query.Proceed())
    {
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
        return false;
    }
    uint instance = query.CommittedInstanceID();
    Surface surface = u_surfaces[instance];
    float3 objectNormal = u_normals[surface.firstTriangle + query.CommittedPrimitiveIndex()].xyz;
    hit.normal = normalize(float3(dot(surface.normalRow0.xyz, objectNormal),
                                  dot(surface.normalRow1.xyz, objectNormal),
                                  dot(surface.normalRow2.xyz, objectNormal)));
    hit.distance = query.CommittedRayT();
    hit.material = instance;
#ifdef PATH_TRACE_MAPS
    float3 objectTangent;
    float3 objectBitangent;
    hit.uv = texcoord_at(surface.firstTriangle + query.CommittedPrimitiveIndex(),
                         query.CommittedTriangleBarycentrics(),
                         objectTangent,
                         objectBitangent);
    float3x4 objectToWorld = query.CommittedObjectToWorld3x4();
    hit.tangent = mul(objectToWorld, float4(objectTangent, 0.0));
    hit.bitangent = mul(objectToWorld, float4(objectBitangent, 0.0));
#endif
    return true;
}

bool occluded(float3 origin, float3 direction, float far)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = far;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(u_scene, 0, RAY_TRACING_EVERY, ray);
    while (query.Proceed())
    {
    }
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
#else
// How far along the ray it meets triangle @p t, or -1, and where on it:
// @p barycentric the weights of its second and third corners.
float hit_distance(Triangle t, float3 origin, float3 direction, out float2 barycentric)
{
    barycentric = float2(0.0, 0.0);
    float3 edge1 = t.b.xyz - t.a.xyz;
    float3 edge2 = t.c.xyz - t.a.xyz;
    float3 p = cross(direction, edge2);
    float determinant = dot(edge1, p);
    if (abs(determinant) < 1e-12)
    {
        return -1.0;
    }
    float inverse = 1.0 / determinant;
    float3 s = origin - t.a.xyz;
    float u = dot(s, p) * inverse;
    if (u < 0.0 || u > 1.0)
    {
        return -1.0;
    }
    float3 q = cross(s, edge1);
    float v = dot(direction, q) * inverse;
    if (v < 0.0 || u + v > 1.0)
    {
        return -1.0;
    }
    barycentric = float2(u, v);
    return dot(edge2, q) * inverse;
}

bool hits_box(Node node, float3 origin, float3 inverse, float near, float far)
{
    float3 t0 = (node.boundsMin - origin) * inverse;
    float3 t1 = (node.boundsMax - origin) * inverse;
    float3 low = min(t0, t1);
    float3 high = max(t0, t1);
    near = max(near, max(low.x, max(low.y, low.z)));
    far = min(far, min(high.x, min(high.y, high.z)));
    return near <= far;
}

// The nearest triangle the ray meets before @p far, or -1; with
// @p anyHit, the first one found.
int trace(float3 origin, float3 direction, float far, bool anyHit, out float distance)
{
    distance = far;
    int found = -1;
    if (u_params.nodeCount == 0u)
    {
        return found;
    }
    float3 inverse = float3(direction.x != 0.0 ? 1.0 / direction.x : 1e30,
                            direction.y != 0.0 ? 1.0 / direction.y : 1e30,
                            direction.z != 0.0 ? 1.0 / direction.z : 1e30);
    uint stack[STACK_SIZE];
    uint depth = 0u;
    stack[depth++] = 0u;
    while (depth > 0u)
    {
        Node node = u_nodes[stack[--depth]];
        if (!hits_box(node, origin, inverse, 0.0, distance))
        {
            continue;
        }
        uint first = node.first;
        uint count = node.count;
        if (count == 0u)
        {
            if (depth + 2u <= STACK_SIZE)
            {
                stack[depth++] = first + 1u;
                stack[depth++] = first;
            }
            continue;
        }
        for (uint i = first; i < first + count; ++i)
        {
            float2 barycentric;
            float t = hit_distance(u_triangles[i], origin, direction, barycentric);
            if (t > 0.0 && t < distance)
            {
                distance = t;
                found = int(i);
                if (anyHit)
                {
                    return found;
                }
            }
        }
    }
    return found;
}

bool find_hit(float3 origin, float3 direction, out Hit hit)
{
    clear_hit(hit);
    float distance;
    int found = trace(origin, direction, 1e30, false, distance);
    if (found < 0)
    {
        return false;
    }
    hit.distance = distance;
    Triangle surface = u_triangles[found];
    hit.normal = normalize(cross(surface.b.xyz - surface.a.xyz, surface.c.xyz - surface.a.xyz));
    hit.material = uint(surface.a.w);
#ifdef PATH_TRACE_MAPS
    float2 barycentric;
    hit_distance(surface, origin, direction, barycentric);
    hit.uv = texcoord_at(uint(found), barycentric, hit.tangent, hit.bitangent);
#endif
    return true;
}

bool occluded(float3 origin, float3 direction, float far)
{
    float distance;
    return trace(origin, direction, far, true, distance) >= 0;
}
#endif

path_tracing_material material_of(Material record)
{
    path_tracing_material m;
    m.base_color = record.baseColorMetalness.rgb;
    m.metalness = record.baseColorMetalness.w;
    m.dielectric_f0 = record.dielectricF0Roughness.rgb;
    m.roughness = record.dielectricF0Roughness.w;
    m.specular_weight = record.emissionSpecularWeight.w;
    m.sheen_color = record.sheenColorRoughness.rgb;
    m.sheen_roughness = record.sheenColorRoughness.w;
    m.clearcoat = record.clearcoatTransmission.x;
    m.clearcoat_roughness = record.clearcoatTransmission.y;
    m.transmission = record.clearcoatTransmission.z;
    return m;
}

#ifdef PATH_TRACE_MAPS
uint map_word(Material record, uint word)
{
    uint4 block = word < 4u ? record.maps0 : (word < 8u ? record.maps1 : record.maps2);
    return block[word & 3u];
}

bool has_map(Material record, uint map)
{
    return (record.maps2.z & (1u << map)) != 0u;
}

#ifdef PATH_TRACE_MAP_ARRAY
// @p x wrapped as an assets::texture_wrap: repeat, clamp to the edge, or
// repeat with every other tile mirrored.
float wrap_coordinate(float x, uint mode)
{
    if (mode == 1u)
    {
        return saturate(x);
    }
    if (mode == 2u)
    {
        float t = frac(x * 0.5) * 2.0;
        return t <= 1.0 ? t : 2.0 - t;
    }
    return frac(x);
}

float4 sample_map(Material record, uint map, float2 uv)
{
    uint layer = map_word(record, 2u * map);
    uint wrap = map_word(record, 2u * map + 1u);
    float2 wrapped = float2(wrap_coordinate(uv.x, wrap & 3u), wrap_coordinate(uv.y, (wrap >> 2u) & 3u));
    return u_map_array.SampleLevel(u_map_array_sampler, float3(wrapped, float(layer)), 0.0);
}
#else
float4 sample_map(Material record, uint map, float2 uv)
{
    uint textureIndex = map_word(record, 2u * map);
    uint samplerIndex = map_word(record, 2u * map + 1u);
    return bindless_textures_2d[NonUniformResourceIndex(textureIndex)].SampleLevel(
        bindless_samplers[NonUniformResourceIndex(samplerIndex)], uv, 0.0);
}
#endif

// The hit's material, emission and shading normal with its maps read:
// @p normal faces the ray and stays the geometric normal where the
// triangle has no frame or the turned normal would face away from the ray.
void apply_maps(Material record, Hit hit, float3 toViewer, inout path_tracing_material m, inout float3 emission,
                inout float3 normal)
{
    if (has_map(record, MAP_ALBEDO))
    {
        m.base_color *= sample_map(record, MAP_ALBEDO, hit.uv).rgb;
    }
    if ((record.maps2.z & MAP_ORM_BIT) != 0u)
    {
        float3 orm = sample_map(record, MAP_METALNESS, hit.uv).rgb;
        m.roughness *= orm.g;
        m.metalness *= orm.b;
    }
    else
    {
        if (has_map(record, MAP_METALNESS))
        {
            m.metalness *= sample_map(record, MAP_METALNESS, hit.uv).r;
        }
        if (has_map(record, MAP_ROUGHNESS))
        {
            m.roughness *= sample_map(record, MAP_ROUGHNESS, hit.uv).r;
        }
    }
    if (has_map(record, MAP_EMISSIVE))
    {
        emission *= sample_map(record, MAP_EMISSIVE, hit.uv).rgb;
    }
    if (has_map(record, MAP_NORMAL))
    {
        float3 tangent = hit.tangent - normal * dot(normal, hit.tangent);
        float length2 = dot(tangent, tangent);
        if (length2 > 1e-20)
        {
            tangent *= rsqrt(length2);
            float3 bitangent = cross(normal, tangent);
            if (dot(bitangent, hit.bitangent) < 0.0)
            {
                bitangent = -bitangent;
            }
            float3 sampled = sample_map(record, MAP_NORMAL, hit.uv).xyz * 2.0 - 1.0;
            float3 turned = normalize(tangent * sampled.x + bitangent * sampled.y + normal * sampled.z);
            if (dot(turned, toViewer) > 0.0)
            {
                normal = turned;
            }
        }
    }
}
#endif

// An orthonormal frame about the unit normal @p n (Duff et al. 2017).
void frame_of(float3 n, out float3 t, out float3 b)
{
    float signZ = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (signZ + n.z);
    float c = n.x * n.y * a;
    t = float3(1.0 + signZ * n.x * n.x * a, signZ * c, -signZ * n.x);
    b = float3(c, signZ + n.y * n.y * a, -n.y);
}

[numthreads(8, 8, 1)] void cs_main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= u_params.width || id.y >= u_params.height)
    {
        return;
    }
    uint pixel = id.y * u_params.width + id.x;
    float bias = u_params.ray.x;
    float3 sum = float3(0.0, 0.0, 0.0);
    for (uint s = 0u; s < u_params.samplesPerFrame; ++s)
    {
        uint state = pcg(u_params.seed ^ pcg(pixel ^ pcg(u_params.sampleBase + s)));
        // A random point of the pixel, from its top-left corner; NDC is
        // y-up with depth from 0 at the near plane to 1 at the far one.
        float2 uv = (float2(id.xy) + float2(next_random(state), next_random(state))) /
                    float2(u_params.width, u_params.height);
        float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        float4 nearPoint = mul(u_params.inverseViewProjection, float4(ndc, 0.0, 1.0));
        float4 farPoint = mul(u_params.inverseViewProjection, float4(ndc, 1.0, 1.0));
        float3 origin = nearPoint.xyz / nearPoint.w;
        float3 direction = normalize(farPoint.xyz / farPoint.w - origin);

        float3 throughput = float3(1.0, 1.0, 1.0);
        float3 radiance = float3(0.0, 0.0, 0.0);
        for (uint bounce = 0u; bounce <= u_params.bounces; ++bounce)
        {
            Hit hit;
            if (!find_hit(origin, direction, hit))
            {
                radiance += throughput * sky_radiance(direction);
                break;
            }
            float distance = hit.distance;
            Material record = u_materials[hit.material];
            path_tracing_material m = material_of(record);
            float3 normal = hit.normal;
            // Both faces of a surface face the ray that meets them.
            if (dot(normal, direction) > 0.0)
            {
                normal = -normal;
            }
            float3 p = origin + direction * distance;
            // The rays leave off the geometric surface, on the side they go.
            float3 geometric = normal;
            float3 emission = record.emissionSpecularWeight.rgb;
#ifdef PATH_TRACE_MAPS
            apply_maps(record, hit, -direction, m, emission, normal);
#endif
            radiance += throughput * emission;

            float3 t;
            float3 b;
            frame_of(normal, t, b);
            float3 toViewer = -direction;
            float3 v = float3(dot(toViewer, t), dot(toViewer, b), dot(toViewer, normal));

            // The lights, each through a shadow ray: what arrives, its
            // cosine included, times the scattering without its cosine.
            for (uint i = 0u; i < u_params.lightCount; ++i)
            {
                float3 arriving;
                float3 toLight;
                float far;
                if (!traced_light_arriving(u_lights[i], p, normal, state, arriving, toLight, far))
                {
                    continue;
                }
                // As a bounce does, a light on the other side of the surface
                // itself from the side the turned normal puts it is not seen.
                bool lightAbove = dot(toLight, geometric) > 0.0;
                if (lightAbove != (dot(toLight, normal) > 0.0) ||
                    occluded(p + geometric * (lightAbove ? bias : -bias), toLight, far - bias))
                {
                    continue;
                }
                float3 l = float3(dot(toLight, t), dot(toLight, b), dot(toLight, normal));
                radiance += throughput * arriving * path_tracing_bsdf(m, v, l) / max(l.z, 1e-6);
            }
            if (bounce == u_params.bounces)
            {
                break;
            }

            path_tracing_sample next =
                sample_path_tracing_bsdf(m, v, next_random(state), next_random(state), next_random(state));
            if (!(next.pdf > 0.0))
            {
                break;
            }
            direction = normalize(t * next.direction.x + b * next.direction.y + normal * next.direction.z);
            // A direction sampled about a normal the normal map turned can
            // fall on the other side of the surface itself from the side the
            // sample means (a reflection below it, a transmission above it):
            // the path ends there rather than pass through the surface.
            bool leaves_above = dot(direction, geometric) > 0.0;
            if (leaves_above != (next.direction.z > 0.0))
            {
                break;
            }
            throughput *= next.weight;
            origin = p + geometric * (leaves_above ? bias : -bias);
            if (bounce >= 3u)
            {
                float survive = min(max(throughput.x, max(throughput.y, throughput.z)), 0.95);
                if (next_random(state) >= survive)
                {
                    break;
                }
                throughput /= survive;
            }
        }
        // A NaN or an infinity from a degenerate surface is dropped, never
        // summed: its exponent bits are all set. From the bit pattern, as
        // WGSL has no isfinite().
        if (all((asuint(radiance) & 0x7f800000u) != 0x7f800000u))
        {
            sum += radiance;
        }
    }
    u_accumulation[pixel] += float4(sum, float(u_params.samplesPerFrame));
}
