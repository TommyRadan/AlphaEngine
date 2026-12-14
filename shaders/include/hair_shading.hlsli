// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The hair shading model: Marschner's R, TT and TRT lobes of a fibre and
// the light scattered among fibres, spread evenly. Its CPU twin, with the
// derivation, is rendering_engine/hair/hair_shading.hpp.

#ifndef AE_HAIR_SHADING_HLSLI
#define AE_HAIR_SHADING_HLSLI

#define HAIR_IOR 1.55
#define HAIR_MIN_ROUGHNESS 0.15
#define HAIR_PI 3.14159265

struct HairShading
{
    float3 color;
    float roughness;
    float cuticleTilt;
    float multipleScattering;
};

float hair_schlick(float cosine)
{
    float f0 = ((HAIR_IOR - 1.0) / (HAIR_IOR + 1.0)) * ((HAIR_IOR - 1.0) / (HAIR_IOR + 1.0));
    float m = 1.0 - saturate(cosine);
    return f0 + (1.0 - f0) * m * m * m * m * m;
}

float hair_gaussian(float x, float deviation)
{
    return exp(-x * x / (2.0 * deviation * deviation)) / (deviation * sqrt(2.0 * HAIR_PI));
}

float hair_longitudinal(float thetaI, float thetaO, float alpha, float beta)
{
    return hair_gaussian(thetaI + thetaO - 2.0 * alpha, 2.0 * beta);
}

// The lobes' attenuations at the viewer's longitudinal cosine: x of r the
// reflection, then the transmission, the internal reflection and the
// multiple scattering per channel.
void hair_attenuations(HairShading hair, float cosViewer, out float r, out float3 tt, out float3 trt, out float3 ms)
{
    float3 color = saturate(hair.color);
    float fresnel = hair_schlick(cosViewer);
    float transmitted = (1.0 - fresnel) * (1.0 - fresnel);
    float3 through = color * transmitted;
    float3 inside = color * color * (transmitted * fresnel);
    float3 left = max(1.0 - through - inside - fresnel, 0.0);
    float share = saturate(hair.multipleScattering);
    r = fresnel;
    tt = through * (1.0 - share);
    trt = inside * (1.0 - share);
    ms = (through + inside + left) * color * share;
}

// The light the fibre of tangent T scatters toward V per unit of radiance
// arriving from L, the fibre's projected cosine included.
float3 hair_scattering(HairShading hair, float3 T, float3 V, float3 L)
{
    T = normalize(T);
    float sinI = clamp(dot(T, L), -1.0, 1.0);
    float sinO = clamp(dot(T, V), -1.0, 1.0);
    float cosI = sqrt(max(1.0 - sinI * sinI, 0.0));
    float cosO = sqrt(max(1.0 - sinO * sinO, 0.0));
    float thetaI = asin(sinI);
    float thetaO = asin(sinO);

    float3 lp = L - T * sinI;
    float3 vp = V - T * sinO;
    float projected = length(lp) * length(vp);
    float cosPhi = projected > 1e-6 ? clamp(dot(lp, vp) / projected, -1.0, 1.0) : 1.0;
    float cosHalfPhi = sqrt(saturate(0.5 + 0.5 * cosPhi));
    float sin2HalfPhi = saturate(0.5 - 0.5 * cosPhi);

    float roughness = clamp(hair.roughness, HAIR_MIN_ROUGHNESS, 1.0);
    float betaR = max(roughness * roughness, 0.01);
    float betaTT = max(betaR * 0.5, 0.01);
    float betaTRT = betaR * 2.0;
    float tilt = hair.cuticleTilt;

    float r;
    float3 tt;
    float3 trt;
    float3 ms;
    hair_attenuations(hair, cosO, r, tt, trt, ms);

    float nReflect = cosHalfPhi * 0.25;
    float k = clamp(0.5 / (roughness * roughness), 1.0, 64.0);
    float nTransmit = pow(sin2HalfPhi, k) * sqrt(k + 0.25) / (2.0 * sqrt(HAIR_PI));

    float mR = hair_longitudinal(thetaI, thetaO, -tilt, betaR);
    float mTT = hair_longitudinal(thetaI, thetaO, tilt * 0.5, betaTT);
    float mTRT = hair_longitudinal(thetaI, thetaO, tilt * 1.5, betaTRT);
    return (r * mR * nReflect + tt * (mTT * nTransmit) + trt * (mTRT * nReflect)) * cosI +
           ms * (cosI / (HAIR_PI * HAIR_PI));
}

// The share of a uniform light the fibres scatter toward a viewer at
// longitudinal sine sinViewer.
float3 hair_ambient_albedo(HairShading hair, float sinViewer)
{
    float r;
    float3 tt;
    float3 trt;
    float3 ms;
    hair_attenuations(hair, sqrt(max(1.0 - sinViewer * sinViewer, 0.0)), r, tt, trt, ms);
    return r + tt + trt + ms;
}

#endif // AE_HAIR_SHADING_HLSLI
