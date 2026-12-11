// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The standard material's scattering as the reference path tracer shades a
// hit with it: evaluation, sampling and density, in the hit's shading frame
// (the normal along +Z, v toward the viewer above the surface, l toward the
// light). The CPU twin is rendering_engine/lighting/path_tracing_brdf.hpp,
// which describes the layers: a clear coat over a sheen over a GGX specular
// lobe, a Lambertian diffuse lobe and a thin-walled transmission, every
// term symmetric in v and l and none passing on more than it takes in.
#ifndef AE_PATH_TRACING_BRDF_HLSLI
#define AE_PATH_TRACING_BRDF_HLSLI

#include "include/constants.hlsli"

// The least perceptual roughness a lobe is drawn at.
static const float PATH_TRACING_MIN_ROUGHNESS = 0.02;
static const float PATH_TRACING_CLEARCOAT_F0 = 0.04;
static const float PATH_TRACING_MIN_SHEEN_ROUGHNESS = 0.07;

struct path_tracing_material
{
    float3 base_color;
    float metalness;
    float roughness;
    float3 dielectric_f0;
    float specular_weight;
    float clearcoat;
    float clearcoat_roughness;
    float3 sheen_color;
    float sheen_roughness;
    float transmission;
};

struct path_tracing_sample
{
    float3 direction;
    // The scattering times the cosine over the density.
    float3 weight;
    // The density over solid angle; 0 for no sample.
    float pdf;
};

path_tracing_material path_tracing_default_material()
{
    path_tracing_material m;
    m.base_color = (float3)1.0;
    m.metalness = 0.0;
    m.roughness = 0.5;
    m.dielectric_f0 = (float3)0.04;
    m.specular_weight = 1.0;
    m.clearcoat = 0.0;
    m.clearcoat_roughness = 0.0;
    m.sheen_color = (float3)0.0;
    m.sheen_roughness = 0.0;
    m.transmission = 0.0;
    return m;
}

float path_tracing_luminance(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float path_tracing_alpha(float roughness)
{
    float r = max(roughness, PATH_TRACING_MIN_ROUGHNESS);
    return r * r;
}

float path_tracing_schlick_weight(float cosine)
{
    float m = saturate(1.0 - cosine);
    float m2 = m * m;
    return m2 * m2 * m;
}

float3 path_tracing_fresnel(float3 f0, float f90, float cosine)
{
    return f0 + (f90 - f0) * path_tracing_schlick_weight(cosine);
}

float path_tracing_fresnel_scalar(float f0, float f90, float cosine)
{
    return f0 + (f90 - f0) * path_tracing_schlick_weight(cosine);
}

float path_tracing_ggx_d(float3 h, float alpha)
{
    if (h.z <= 0.0)
    {
        return 0.0;
    }
    float a2 = alpha * alpha;
    float d = h.z * h.z * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

float path_tracing_ggx_lambda(float3 w, float alpha)
{
    float z2 = w.z * w.z;
    if (z2 <= 0.0)
    {
        return 0.0;
    }
    float tan2 = max(1.0 - z2, 0.0) / z2;
    return 0.5 * (sqrt(1.0 + alpha * alpha * tan2) - 1.0);
}

float path_tracing_ggx_g1(float3 w, float alpha)
{
    return 1.0 / (1.0 + path_tracing_ggx_lambda(w, alpha));
}

float path_tracing_ggx_g2(float3 v, float3 l, float alpha)
{
    return 1.0 / (1.0 + path_tracing_ggx_lambda(v, alpha) + path_tracing_ggx_lambda(l, alpha));
}

// D G2 / (4 n.v n.l), v and l above the surface.
float path_tracing_ggx_lobe(float3 v, float3 l, float alpha)
{
    float3 h = normalize(v + l);
    return path_tracing_ggx_d(h, alpha) * path_tracing_ggx_g2(v, l, alpha) / (4.0 * v.z * l.z);
}

// D_v(h) / (4 v.h): the density of l reflected about a visible normal.
float path_tracing_ggx_pdf(float3 v, float3 l, float alpha)
{
    if (l.z <= 0.0)
    {
        return 0.0;
    }
    float3 h = normalize(v + l);
    return path_tracing_ggx_g1(v, alpha) * path_tracing_ggx_d(h, alpha) / (4.0 * v.z);
}

// A visible normal of GGX seen from v (Heitz 2018).
float3 path_tracing_sample_visible_normal(float3 v, float alpha, float u1, float u2)
{
    float3 vh = normalize(float3(alpha * v.x, alpha * v.y, v.z));
    float length2 = vh.x * vh.x + vh.y * vh.y;
    float3 t1 = length2 > 0.0 ? float3(-vh.y, vh.x, 0.0) / sqrt(length2) : float3(1.0, 0.0, 0.0);
    float3 t2 = cross(vh, t1);
    float r = sqrt(u1);
    float phi = 2.0 * PI * u2;
    float p1 = r * cos(phi);
    float s = 0.5 * (1.0 + vh.z);
    float p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * r * sin(phi);
    float3 nh = t1 * p1 + t2 * p2 + vh * sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0));
    return normalize(float3(alpha * nh.x, alpha * nh.y, max(nh.z, 0.0)));
}

float3 path_tracing_reflect(float3 v, float3 h)
{
    return h * (2.0 * dot(v, h)) - v;
}

float3 path_tracing_sample_cosine(float u1, float u2)
{
    float r = sqrt(u1);
    float phi = 2.0 * PI * u2;
    return float3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - u1, 0.0)));
}

float path_tracing_charlie_d(float nDotH, float roughness)
{
    float r = max(roughness, PATH_TRACING_MIN_SHEEN_ROUGHNESS);
    float inverse = 1.0 / (r * r);
    float sin2 = max(1.0 - nDotH * nDotH, 0.0);
    return (2.0 + inverse) * pow(sin2, inverse * 0.5) / (2.0 * PI);
}

float path_tracing_neubelt_v(float nDotL, float nDotV)
{
    return 1.0 / (4.0 * (nDotL + nDotV - nDotL * nDotV));
}

// The base's F0 and f90, and how much of the base the sheen takes.
void path_tracing_terms(path_tracing_material m, out float3 f0, out float f90, out float sheen)
{
    float metal = saturate(m.metalness);
    float weight = saturate(m.specular_weight);
    float3 dielectric = m.dielectric_f0 * weight;
    f0 = dielectric + (m.base_color - dielectric) * metal;
    f90 = weight + (1.0 - weight) * metal;
    sheen = saturate(max(m.sheen_color.x, max(m.sheen_color.y, m.sheen_color.z)));
}

// The probabilities of the clear coat, sheen, specular, diffuse and
// transmission lobes seen from v, summing to 1, in that order (the diffuse
// in w, the transmission in the last).
void path_tracing_lobe_weights(path_tracing_material m,
                               float3 f0,
                               float f90,
                               float sheen,
                               float3 v,
                               out float4 weights,
                               out float transmissionWeight)
{
    float coat = saturate(m.clearcoat) * path_tracing_fresnel_scalar(PATH_TRACING_CLEARCOAT_F0, 1.0, v.z);
    float through = 1.0 - coat;
    float base = through * (1.0 - sheen);
    float specular = path_tracing_luminance(path_tracing_fresnel(f0, f90, v.z));
    float dielectric = (1.0 - saturate(m.metalness)) * path_tracing_luminance(m.base_color) * max(1.0 - specular, 0.0);
    float transmission = saturate(m.transmission);
    weights = float4(coat, through * sheen, base * specular, base * dielectric * (1.0 - transmission));
    transmissionWeight = base * dielectric * transmission;
    float total = weights.x + weights.y + weights.z + weights.w + transmissionWeight;
    if (total <= 0.0)
    {
        weights = float4(0.0, 0.0, 0.0, 1.0);
        transmissionWeight = 0.0;
        return;
    }
    weights /= total;
    transmissionWeight /= total;
}

// The scattering from l toward v times |l.z|.
float3 path_tracing_bsdf(path_tracing_material m, float3 v, float3 l)
{
    if (v.z <= 0.0 || l.z == 0.0)
    {
        return (float3)0.0;
    }
    float3 f0;
    float f90;
    float sheenWeight;
    path_tracing_terms(m, f0, f90, sheenWeight);
    float clearcoat = saturate(m.clearcoat);
    float metal = saturate(m.metalness);
    float alpha = path_tracing_alpha(m.roughness);

    if (l.z < 0.0)
    {
        float3 mirrored = float3(l.x, l.y, -l.z);
        float3 h = normalize(v + mirrored);
        float3 notReflected = 1.0 - path_tracing_fresnel(f0, f90, dot(v, h));
        float through = (1.0 - clearcoat * path_tracing_fresnel_scalar(PATH_TRACING_CLEARCOAT_F0, 1.0, v.z)) *
                        (1.0 - clearcoat * path_tracing_fresnel_scalar(PATH_TRACING_CLEARCOAT_F0, 1.0, mirrored.z));
        float3 transmitted = m.base_color * notReflected *
                             ((1.0 - metal) * saturate(m.transmission) * path_tracing_ggx_lobe(v, mirrored, alpha));
        return transmitted * (through * (1.0 - sheenWeight) * mirrored.z);
    }

    float3 h = normalize(v + l);
    float vDotH = dot(v, h);
    float coat = clearcoat * path_tracing_fresnel_scalar(PATH_TRACING_CLEARCOAT_F0, 1.0, vDotH) *
                 path_tracing_ggx_lobe(v, l, path_tracing_alpha(m.clearcoat_roughness));
    float through = (1.0 - clearcoat * path_tracing_fresnel_scalar(PATH_TRACING_CLEARCOAT_F0, 1.0, v.z)) *
                    (1.0 - clearcoat * path_tracing_fresnel_scalar(PATH_TRACING_CLEARCOAT_F0, 1.0, l.z));
    float3 sheen = m.sheen_color * (path_tracing_charlie_d(h.z, m.sheen_roughness) * path_tracing_neubelt_v(l.z, v.z));
    float3 f = path_tracing_fresnel(f0, f90, vDotH);
    float3 specular = f * path_tracing_ggx_lobe(v, l, alpha);
    float3 diffuse = m.base_color * (1.0 - path_tracing_fresnel(f0, f90, v.z)) * (1.0 - path_tracing_fresnel(f0, f90, l.z)) *
                     ((1.0 - metal) * (1.0 - saturate(m.transmission)) / PI);
    float3 base = sheen + (specular + diffuse) * (1.0 - sheenWeight);
    return (coat + base * through) * l.z;
}

float path_tracing_pdf(path_tracing_material m, float3 v, float3 l)
{
    if (v.z <= 0.0 || l.z == 0.0)
    {
        return 0.0;
    }
    float3 f0;
    float f90;
    float sheen;
    path_tracing_terms(m, f0, f90, sheen);
    float4 weights;
    float transmissionWeight;
    path_tracing_lobe_weights(m, f0, f90, sheen, v, weights, transmissionWeight);
    if (l.z < 0.0)
    {
        return transmissionWeight * path_tracing_ggx_pdf(v, float3(l.x, l.y, -l.z), path_tracing_alpha(m.roughness));
    }
    return weights.x * path_tracing_ggx_pdf(v, l, path_tracing_alpha(m.clearcoat_roughness)) +
           weights.z * path_tracing_ggx_pdf(v, l, path_tracing_alpha(m.roughness)) +
           (weights.y + weights.w) * l.z / PI;
}

// A direction sampled from the scattering seen from v: lobe picks the lobe,
// u1 and u2 the direction.
path_tracing_sample sample_path_tracing_bsdf(path_tracing_material m, float3 v, float lobe, float u1, float u2)
{
    path_tracing_sample s;
    s.direction = float3(0.0, 0.0, 1.0);
    s.weight = (float3)0.0;
    s.pdf = 0.0;
    if (v.z <= 0.0)
    {
        return s;
    }
    float3 f0;
    float f90;
    float sheen;
    path_tracing_terms(m, f0, f90, sheen);
    float4 weights;
    float transmissionWeight;
    path_tracing_lobe_weights(m, f0, f90, sheen, v, weights, transmissionWeight);

    float clearcoatEnd = weights.x;
    float specularEnd = clearcoatEnd + weights.z;
    float transmissionEnd = specularEnd + transmissionWeight;
    float3 l;
    bool transmitted = false;
    if (lobe < clearcoatEnd)
    {
        l = path_tracing_reflect(v, path_tracing_sample_visible_normal(v, path_tracing_alpha(m.clearcoat_roughness), u1, u2));
    }
    else if (lobe < specularEnd)
    {
        l = path_tracing_reflect(v, path_tracing_sample_visible_normal(v, path_tracing_alpha(m.roughness), u1, u2));
    }
    else if (lobe < transmissionEnd)
    {
        float3 reflected =
            path_tracing_reflect(v, path_tracing_sample_visible_normal(v, path_tracing_alpha(m.roughness), u1, u2));
        l = float3(reflected.x, reflected.y, -reflected.z);
        transmitted = true;
    }
    else
    {
        l = path_tracing_sample_cosine(u1, u2);
    }
    if (transmitted ? l.z >= 0.0 : l.z <= 0.0)
    {
        return s;
    }
    float pdf = path_tracing_pdf(m, v, l);
    // An infinite density, from the bit pattern: WGSL has no isinf().
    if (!(pdf > 0.0) || (asuint(pdf) & 0x7fffffffu) == 0x7f800000u)
    {
        return s;
    }
    s.direction = l;
    s.pdf = pdf;
    s.weight = path_tracing_bsdf(m, v, l) / pdf;
    return s;
}

#endif // AE_PATH_TRACING_BRDF_HLSLI
