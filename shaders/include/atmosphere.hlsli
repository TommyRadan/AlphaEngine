// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The physically based atmosphere: the GPU twin of
// rendering_engine/lighting/atmosphere.hpp, whose functions these follow
// one for one, so the sky drawn and the sun colour and environment the CPU
// builds come from one model. Distances are kilometres, coefficients per
// kilometre, directions in the world frame (+Z up, the local zenith).
//
// A pass that includes this header binds the atmosphere_params block and
// the precomputed transmittance and multiple-scattering tables, which the
// functions that read them take with their samplers.
#ifndef AE_ATMOSPHERE_HLSLI
#define AE_ATMOSPHERE_HLSLI

#include "include/atmosphere_phase.hlsli"
#include "include/constants.hlsli"

// The std140 block rendering_engine::pack_atmosphere_block writes.
struct atmosphere_params
{
    float4 rayleighScattering; // xyz per km, w the scale height
    float4 mie;                // scattering, absorption, scale height, anisotropy
    float4 ozone;              // xyz absorption, w the peak's height
    float4 groundAlbedo;       // xyz, w the ozone layer's half-width
    float4 radii;              // the ground's, the top's, the view's, the sun's angular radius
    float4 sunDirection;       // xyz toward the sun, w the disk's intensity
    float4 sunIlluminance;     // xyz outside the atmosphere, w 1 with a sun, 0 without
};

// The tables' sizes (atmosphere_model's constants).
static const float2 ATMOSPHERE_TRANSMITTANCE_SIZE = float2(256.0, 64.0);
static const float ATMOSPHERE_MULTIPLE_SCATTERING_SIZE = 32.0;
static const float2 ATMOSPHERE_SKY_VIEW_SIZE = float2(192.0, 108.0);
static const uint ATMOSPHERE_SKY_STEPS = 32;

struct atmosphere_medium
{
    float3 rayleighScattering;
    float mieScattering;
    float3 scattering;
    float3 extinction;
};

float atmosphere_to_texel_coord(float x, float size)
{
    return 0.5 / size + x * (size - 1.0) / size;
}

float atmosphere_from_texel_coord(float u, float size)
{
    return saturate((u - 0.5 / size) * size / (size - 1.0));
}

float atmosphere_safe_sqrt(float x)
{
    return sqrt(max(x, 0.0));
}

atmosphere_medium sample_atmosphere_medium(atmosphere_params p, float height)
{
    float h = max(height, 0.0);
    float rayleighDensity = exp(-h / p.rayleighScattering.w);
    float mieDensity = exp(-h / p.mie.z);
    float ozoneDensity = max(0.0, 1.0 - abs(h - p.ozone.w) / max(p.groundAlbedo.w, 1e-3));

    atmosphere_medium medium;
    medium.rayleighScattering = p.rayleighScattering.xyz * rayleighDensity;
    medium.mieScattering = p.mie.x * mieDensity;
    medium.scattering = medium.rayleighScattering + medium.mieScattering;
    medium.extinction = medium.rayleighScattering + (p.mie.x + p.mie.y) * mieDensity + p.ozone.xyz * ozoneDensity;
    return medium;
}

float distance_to_sphere(float r, float mu, float radius)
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

bool ray_meets_ground(float r, float mu, float bottom)
{
    return mu < 0.0 && r * r * (mu * mu - 1.0) + bottom * bottom >= 0.0;
}

float2 transmittance_uv_from_params(float r, float mu, float bottom, float top)
{
    float h = atmosphere_safe_sqrt(top * top - bottom * bottom);
    float rho = atmosphere_safe_sqrt(r * r - bottom * bottom);
    float d = max(-r * mu + atmosphere_safe_sqrt(r * r * (mu * mu - 1.0) + top * top), 0.0);
    float dMin = top - r;
    float dMax = rho + h;
    float xMu = dMax > dMin ? (d - dMin) / (dMax - dMin) : 0.0;
    float xR = h > 0.0 ? rho / h : 0.0;
    return float2(atmosphere_to_texel_coord(saturate(xMu), ATMOSPHERE_TRANSMITTANCE_SIZE.x),
                  atmosphere_to_texel_coord(saturate(xR), ATMOSPHERE_TRANSMITTANCE_SIZE.y));
}

float2 sky_view_uv_from_params(bool meetsGround, float viewZenithCos, float lightViewCos, float r, float bottom)
{
    float horizonDistance = atmosphere_safe_sqrt(r * r - bottom * bottom);
    float beta = acos(clamp(horizonDistance / r, -1.0, 1.0));
    float zenithHorizonAngle = PI - beta;
    float viewZenith = acos(clamp(viewZenithCos, -1.0, 1.0));

    float v;
    if (!meetsGround)
    {
        float coord = saturate(viewZenith / zenithHorizonAngle);
        coord = 1.0 - sqrt(1.0 - coord);
        v = coord * 0.5;
    }
    else
    {
        float coord = beta > 0.0 ? saturate((viewZenith - zenithHorizonAngle) / beta) : 0.0;
        v = sqrt(coord) * 0.5 + 0.5;
    }
    float u = sqrt(saturate(-lightViewCos * 0.5 + 0.5));
    return float2(atmosphere_to_texel_coord(u, ATMOSPHERE_SKY_VIEW_SIZE.x),
                  atmosphere_to_texel_coord(v, ATMOSPHERE_SKY_VIEW_SIZE.y));
}

float2 sky_view_params_from_uv(float2 uv, float r, float bottom)
{
    float u = atmosphere_from_texel_coord(uv.x, ATMOSPHERE_SKY_VIEW_SIZE.x);
    float v = atmosphere_from_texel_coord(uv.y, ATMOSPHERE_SKY_VIEW_SIZE.y);
    float horizonDistance = atmosphere_safe_sqrt(r * r - bottom * bottom);
    float beta = acos(clamp(horizonDistance / r, -1.0, 1.0));
    float zenithHorizonAngle = PI - beta;

    float viewZenith;
    if (v < 0.5)
    {
        float coord = 1.0 - 2.0 * v;
        coord = 1.0 - coord * coord;
        viewZenith = zenithHorizonAngle * coord;
    }
    else
    {
        float coord = 2.0 * v - 1.0;
        viewZenith = zenithHorizonAngle + beta * coord * coord;
    }
    return float2(cos(viewZenith), -(u * u * 2.0 - 1.0));
}

// The cosine between the horizontal directions of the view and the sun,
// the sky-view table's column; 1 where either is vertical.
float atmosphere_light_view_cos(float3 viewDir, float3 sunDir)
{
    float2 v = viewDir.xy;
    float2 s = sunDir.xy;
    float lengths = length(v) * length(s);
    return lengths > 1e-5 ? clamp(dot(v, s) / lengths, -1.0, 1.0) : 1.0;
}

float3 atmosphere_transmittance(atmosphere_params p, Texture2D table, SamplerState tableSampler, float r, float mu)
{
    float2 uv = transmittance_uv_from_params(r, mu, p.radii.x, p.radii.y);
    return table.SampleLevel(tableSampler, uv, 0.0).rgb;
}

float3 atmosphere_sun_transmittance(atmosphere_params p,
                                    Texture2D table,
                                    SamplerState tableSampler,
                                    float r,
                                    float mu)
{
    if (ray_meets_ground(r, mu, p.radii.x))
    {
        return float3(0.0, 0.0, 0.0);
    }
    return atmosphere_transmittance(p, table, tableSampler, r, mu);
}

float3 atmosphere_multiple_scattering(atmosphere_params p,
                                      Texture2D table,
                                      SamplerState tableSampler,
                                      float r,
                                      float muSun)
{
    float2 uv = float2(atmosphere_to_texel_coord(saturate(muSun * 0.5 + 0.5), ATMOSPHERE_MULTIPLE_SCATTERING_SIZE),
                       atmosphere_to_texel_coord(saturate((r - p.radii.x) / (p.radii.y - p.radii.x)),
                                                 ATMOSPHERE_MULTIPLE_SCATTERING_SIZE));
    return table.SampleLevel(tableSampler, uv, 0.0).rgb;
}

float3 atmosphere_integrate_step(float3 source, float3 extinction, float dt)
{
    float3 stepTransmittance = exp(-extinction * dt);
    return select(extinction > 0.0, (source - source * stepTransmittance) / max(extinction, 1e-12), source * dt);
}

// atmosphere_model::march_air: adds to the light scattered in and what is
// let through along a ray the stretch of dt kilometres around distance t,
// lit and dimmed as the air is at t. The ray runs along the unit viewDir
// from radius r; phaseR and phaseM are the phase functions at its angle to
// the sun. Below the ground the air stays the ground's.
void atmosphere_march_air(atmosphere_params p,
                          Texture2D transmittance,
                          SamplerState transmittanceSampler,
                          Texture2D multipleScattering,
                          SamplerState multipleScatteringSampler,
                          float r,
                          float3 viewDir,
                          float3 sunDir,
                          float3 sunIlluminance,
                          float phaseR,
                          float phaseM,
                          float t,
                          float dt,
                          inout float3 inScattering,
                          inout float3 throughput)
{
    float bottom = p.radii.x;
    float3 position = float3(0.0, 0.0, r) + viewDir * t;
    float fromCenter = length(position);
    float muSun = dot(position / fromCenter, sunDir);
    float radius = max(fromCenter, bottom);
    atmosphere_medium medium = sample_atmosphere_medium(p, radius - bottom);
    float3 sunLight = atmosphere_sun_transmittance(p, transmittance, transmittanceSampler, radius, muSun);
    float3 single = sunLight * (medium.rayleighScattering * phaseR + medium.mieScattering * phaseM);
    float3 multiple =
        atmosphere_multiple_scattering(p, multipleScattering, multipleScatteringSampler, radius, muSun) * medium.scattering;
    inScattering += throughput * atmosphere_integrate_step((single + multiple) * sunIlluminance, medium.extinction, dt);
    throughput *= exp(-medium.extinction * dt);
}

// atmosphere_model::sky_radiance: the sky toward the unit viewDir from
// radius r, the sun toward the unit sunDir with illuminance sunIlluminance.
float3 atmosphere_sky_radiance(atmosphere_params p,
                               Texture2D transmittance,
                               SamplerState transmittanceSampler,
                               Texture2D multipleScattering,
                               SamplerState multipleScatteringSampler,
                               float r,
                               float3 viewDir,
                               float3 sunDir,
                               float3 sunIlluminance)
{
    float bottom = p.radii.x;
    bool ground = ray_meets_ground(r, viewDir.z, bottom);
    float tMax = max(ground ? distance_to_sphere(r, viewDir.z, bottom) : distance_to_sphere(r, viewDir.z, p.radii.y),
                     0.0);
    float cosTheta = dot(viewDir, sunDir);
    float phaseR = rayleigh_phase(cosTheta);
    float phaseM = mie_phase(cosTheta, p.mie.w);

    float3 throughput = float3(1.0, 1.0, 1.0);
    float3 radiance = float3(0.0, 0.0, 0.0);
    for (uint step = 0; step < ATMOSPHERE_SKY_STEPS; ++step)
    {
        float t0 = (float)step / (float)ATMOSPHERE_SKY_STEPS;
        float t1 = (float)(step + 1) / (float)ATMOSPHERE_SKY_STEPS;
        t0 = t0 * t0 * tMax;
        t1 = t1 * t1 * tMax;
        float dt = t1 - t0;
        atmosphere_march_air(p,
                             transmittance,
                             transmittanceSampler,
                             multipleScattering,
                             multipleScatteringSampler,
                             r,
                             viewDir,
                             sunDir,
                             sunIlluminance,
                             phaseR,
                             phaseM,
                             t0 + dt * 0.3,
                             dt,
                             radiance,
                             throughput);
    }
    if (ground)
    {
        float3 position = float3(0.0, 0.0, r) + viewDir * tMax;
        float muGround = dot(normalize(position), sunDir);
        radiance += throughput * sunIlluminance * atmosphere_transmittance(p, transmittance, transmittanceSampler, bottom, muGround) *
                    max(muGround, 0.0) *
                    p.groundAlbedo.xyz / PI;
    }
    return radiance;
}

#endif // AE_ATMOSPHERE_HLSLI
