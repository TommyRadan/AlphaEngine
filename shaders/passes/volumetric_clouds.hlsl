// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Volumetric clouds, stage 1 of 3 (volumetric_clouds_pass): marches the
// cloud layer along each pixel's view ray at a quarter of the view's
// resolution, over the shared fullscreen triangle. The layer is the shell
// between the planet's radius plus its base and plus its top; each step
// reads its density from the weather map's coverage carved by the shape
// noise and eroded by the detail noise, and its light from the sun, marched
// toward through the layer (Beer's law, with octaves of it for the light
// scattered many times and a powder term), and from the sky around it.
// Writes the light scattered toward the camera in rgb and the
// transmittance through the clouds in a; the start of every ray is jittered
// per pixel and frame, which the temporal stage averages. While the view has
// an aerial perspective volume, the clouds are seen through the air in front
// of them.

#include "include/aerial_perspective_volume.hlsli"
#include "include/bindings.hlsli"
#include "include/constants.hlsli"
#include "include/coordinates.hlsli"
#include "include/depth_utils.hlsli"
#include "include/fullscreen.hlsli"

// The std140 block rendering_engine::pack_cloud_block writes.
struct cloud_params
{
    float4 radii;    // the planet's, the layer's base, the layer's top, the camera's (metres)
    float4 shape;    // coverage, density, detail strength, thickness
    float4 scales;   // the inverse spans of the shape, detail and weather noises, the fade distance
    float4 march;    // the wind's offset (xy), the march's reach, its steps
    float4 phase;    // forward and backward anisotropy, the backward weight, the light steps
    float4 sun;      // xyz toward the sun, w the noise frame
    float4 sunLight; // rgb the sun's light at the layer, w the ambient strength
    float4 ambient;  // rgb the sky's radiance around the layer
    float4 camera;   // xyz the camera's world position, w the ground's height
    float4x4 invViewProj;
    float4 air; // where the aerial perspective volume's near and far slices end (kilometres), 0 without one
};

[[vk::binding(0, 0)]] ConstantBuffer<cloud_params> u_clouds;
[[vk::binding(1, 0)]] Texture3D shape_noise;
[[vk::binding(1 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState shape_noise_sampler;
[[vk::binding(2, 0)]] Texture3D detail_noise;
[[vk::binding(2 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState detail_noise_sampler;
[[vk::binding(3, 0)]] Texture2D weather_map;
[[vk::binding(3 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState weather_map_sampler;
[[vk::binding(4, 0)]] Texture3D aerial_perspective_volume;
[[vk::binding(4 + BINDING_SAMPLER_OFFSET, 0)]] SamplerState aerial_perspective_volume_sampler;

static const uint CLOUD_MAX_STEPS = 128;
static const uint CLOUD_MAX_LIGHT_STEPS = 16;
static const uint CLOUD_SCATTERING_OCTAVES = 3;

float remap(float value, float low, float high, float newLow, float newHigh)
{
    return newLow + (value - low) / max(high - low, 1e-5) * (newHigh - newLow);
}

float henyey_greenstein(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

float interleaved_gradient_noise(float2 pixel, float frame)
{
    pixel += 5.588238 * frame;
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// The distance along a ray from radius r at zenith cosine mu to the sphere
// of the given radius: the far crossing from inside, the near one from
// outside, negative when it misses (atmosphere.hlsli's twin, in metres).
float cloud_distance_to_sphere(float r, float mu, float radius)
{
    float discriminant = r * r * (mu * mu - 1.0) + radius * radius;
    if (discriminant < 0.0)
    {
        return -1.0;
    }
    float root = sqrt(discriminant);
    if (r <= radius)
    {
        return -r * mu + root;
    }
    float t = -r * mu - root;
    return t >= 0.0 ? t : -1.0;
}

// The cloud's density, from 0 to 1, at horizontal world position xz
// (metres, the wind applied) and height fraction h of the layer.
float cloud_density(cloud_params p, float2 position, float altitude, float h, bool detailed)
{
    if (h <= 0.0 || h >= 1.0)
    {
        return 0.0;
    }
    float2 weather = weather_map.SampleLevel(weather_map_sampler, position * p.scales.z, 0.0).rg;
    // Clouds form where the weather's red, scaled by the coverage, is high;
    // its green sets how high a column of them rises.
    float coverage = saturate(weather.r * p.shape.x * 2.0);
    float column = lerp(0.55, 1.0, weather.g);
    // A cumulus profile: a quick round base, a slow taper to the column's top.
    float profile = saturate(h / 0.08) * saturate((column - h) / (column * 0.55));
    if (coverage <= 0.0 || profile <= 0.0)
    {
        return 0.0;
    }

    float3 shapeCoord = float3(position * p.scales.x, altitude * p.scales.x);
    float4 shape = shape_noise.SampleLevel(shape_noise_sampler, shapeCoord, 0.0);
    float lowFrequency = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
    float base = remap(shape.r, lowFrequency - 1.0, 1.0, 0.0, 1.0) * profile;
    float cloud = saturate(remap(base, 1.0 - coverage, 1.0, 0.0, 1.0)) * coverage;
    if (!detailed || cloud <= 0.0)
    {
        return cloud;
    }

    float3 detailCoord = float3(position * p.scales.y, altitude * p.scales.y);
    float3 detail = detail_noise.SampleLevel(detail_noise_sampler, detailCoord, 0.0).rgb;
    float fine = detail.r * 0.625 + detail.g * 0.25 + detail.b * 0.125;
    // Wispy at the base, billowed toward the top.
    float erosion = lerp(fine, 1.0 - fine, saturate(h * 4.0)) * p.shape.z;
    return saturate(remap(cloud, erosion, 1.0, 0.0, 1.0));
}

float4 ps_main(fullscreen_varyings input) : SV_Target0
{
    cloud_params p = u_clouds;
    float2 ndc = uv_to_ndc(input.texCoord);
    float3 dir = normalize(unproject_ray(p.invViewProj, ndc));

    float planet = p.radii.x;
    float bottom = p.radii.y;
    float top = p.radii.z;
    float r = p.radii.w;
    float mu = dir.z;

    // The stretch of the ray inside the layer: from below, from the base to
    // the top (none once the ground is in the way); from inside, from the
    // camera to the nearer boundary; from above, from the top to the base.
    float tStart;
    float tEnd;
    if (r < bottom)
    {
        bool groundFirst = mu < 0.0 && r * r * (mu * mu - 1.0) + planet * planet >= 0.0;
        if (groundFirst)
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        tStart = cloud_distance_to_sphere(r, mu, bottom);
        tEnd = cloud_distance_to_sphere(r, mu, top);
    }
    else if (r <= top)
    {
        tStart = 0.0;
        float discriminant = r * r * (mu * mu - 1.0) + bottom * bottom;
        bool baseFirst = mu < 0.0 && discriminant >= 0.0;
        tEnd = baseFirst ? -r * mu - sqrt(discriminant) : cloud_distance_to_sphere(r, mu, top);
    }
    else
    {
        tStart = cloud_distance_to_sphere(r, mu, top);
        if (tStart < 0.0)
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        float discriminant = r * r * (mu * mu - 1.0) + bottom * bottom;
        tEnd = discriminant >= 0.0 ? -r * mu - sqrt(discriminant) : tStart + (top - bottom) * 2.0;
    }
    float reach = p.march.z;
    if (tStart < 0.0 || tEnd <= tStart || tStart > reach)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    tEnd = min(tEnd, tStart + reach);

    uint steps = min((uint)p.march.w, CLOUD_MAX_STEPS);
    uint lightSteps = min((uint)p.phase.w, CLOUD_MAX_LIGHT_STEPS);
    float dt = (tEnd - tStart) / (float)steps;
    float jitter = interleaved_gradient_noise(input.position.xy, p.sun.w);

    float3 sunDir = p.sun.xyz;
    float cosTheta = dot(dir, sunDir);
    float lightStep = p.shape.w / (float)max(lightSteps, 1u) * 0.5;

    float3 origin = float3(0.0, 0.0, r);
    float3 radiance = float3(0.0, 0.0, 0.0);
    float transmittance = 1.0;
    float firstHit = -1.0;
    // The distance of what hides the sky, weighted by how much of it each
    // step hides.
    float hiddenDistance = 0.0;
    for (uint step = 0; step < steps; ++step)
    {
        float t = tStart + ((float)step + jitter) * dt;
        float3 local = origin + dir * t;
        float altitude = length(local) - planet;
        float h = (altitude - (bottom - planet)) / (top - bottom);
        float2 position = p.camera.xy + dir.xy * t + p.march.xy;
        float density = cloud_density(p, position, altitude, h, true);
        if (density <= 0.0)
        {
            continue;
        }
        if (firstHit < 0.0)
        {
            firstHit = t;
        }

        // Toward the sun, in steps that grow, the density of the shape alone.
        float opticalDepth = 0.0;
        for (uint i = 0; i < lightSteps; ++i)
        {
            float s = lightStep * ((float)i + 0.5) * (1.0 + (float)i * 0.5);
            float3 lightLocal = local + sunDir * s;
            float lightAltitude = length(lightLocal) - planet;
            float lightH = (lightAltitude - (bottom - planet)) / (top - bottom);
            float2 lightPosition = position + sunDir.xy * s;
            opticalDepth +=
                cloud_density(p, lightPosition, lightAltitude, lightH, false) * lightStep * (1.0 + (float)i * 0.5);
        }
        float extinction = density * p.shape.y;
        float sunOptical = opticalDepth * p.shape.y;
        // The light scattered many times, as octaves of the single
        // scattering (Wrenninge's approximation): each octave half as
        // bright, reaching twice as deep and with a flatter phase. The
        // powder term darkens the edges facing the sun.
        float powder = lerp(1.0, 1.0 - exp(-2.0 * sunOptical - 0.05), 0.5);
        float scattered = 0.0;
        float weight = 1.0;
        float depth = 1.0;
        float flatten = 1.0;
        for (uint octave = 0; octave < CLOUD_SCATTERING_OCTAVES; ++octave)
        {
            float octavePhase = lerp(henyey_greenstein(cosTheta, p.phase.x * flatten),
                                     henyey_greenstein(cosTheta, p.phase.y * flatten),
                                     p.phase.z);
            scattered += weight * octavePhase * exp(-sunOptical * depth);
            weight *= 0.5;
            depth *= 0.5;
            flatten *= 0.5;
        }
        float3 sunLight = p.sunLight.rgb * (scattered * powder);
        float3 skyLight = p.ambient.rgb * (p.sunLight.w * lerp(0.35, 1.0, h));
        float3 source = (sunLight + skyLight) * extinction;
        float stepTransmittance = exp(-extinction * dt);
        radiance += transmittance * (source - source * stepTransmittance) / max(extinction, 1e-6);
        hiddenDistance += transmittance * (1.0 - stepTransmittance) * t;
        transmittance *= stepTransmittance;
        if (transmittance < 0.01)
        {
            break;
        }
    }

    if (firstHit < 0.0)
    {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    if (p.air.x <= 0.0)
    {
        // Far clouds fade into the sky behind them, for the air in front.
        float fade = exp(-firstHit / p.scales.w);
        return float4(radiance * fade, lerp(1.0, transmittance, fade));
    }
    // The air dims the clouds, and what it scatters in front of them takes
    // the place of what the sky they hide already holds. They thin out only
    // over the last quarter of the march's reach, where the march ends.
    float ending = smoothstep(0.0, 1.0, saturate((reach - firstHit) / (reach * 0.25)));
    float hidden = 1.0 - transmittance;
    float kilometres = hiddenDistance / max(hidden, 1e-4) * 0.001;
    aerial_perspective_sample air = sample_aerial_perspective(
        aerial_perspective_volume, aerial_perspective_volume_sampler, ndc, kilometres, p.air.xy);
    radiance = radiance * air.transmittance + air.inScattering * hidden;
    return float4(radiance * ending, lerp(1.0, transmittance, ending));
}
