// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/hair/hair_shading.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        // The normal-incidence reflectance of a fibre of index hair_ior.
        constexpr float k_f0 = ((hair_ior - 1.0f) / (hair_ior + 1.0f)) * ((hair_ior - 1.0f) / (hair_ior + 1.0f));
        // Lower bound of a lobe's longitudinal width, which roughness ≥ hair_min_roughness keeps.
        constexpr float k_min_width = 0.01f;

        float schlick(float cosine)
        {
            const float m = 1.0f - std::clamp(cosine, 0.0f, 1.0f);
            return k_f0 + (1.0f - k_f0) * m * m * m * m * m;
        }

        // A Gaussian of standard deviation `deviation` at `x`, which integrates to 1 over the line.
        float gaussian(float x, float deviation)
        {
            return std::exp(-x * x / (2.0f * deviation * deviation)) /
                   (deviation * std::sqrt(2.0f * std::numbers::pi_v<float>));
        }

        // The longitudinal term of a lobe of width `beta` shifted by `alpha`: a Gaussian in the half angle,
        // so in θi a Gaussian of twice its width around 2 alpha - θo, integrating to at most 1 over θi.
        float longitudinal(float theta_i, float theta_o, float alpha, float beta)
        {
            return gaussian(theta_i + theta_o - 2.0f * alpha, 2.0f * beta);
        }

        float saturate(float value)
        {
            return std::clamp(value, 0.0f, 1.0f);
        }

        math::vec3 safe_normalize(const math::vec3& v, const math::vec3& fallback)
        {
            const float length = math::length(v);
            return length > 1e-6f ? v / length : fallback;
        }

        // The attenuation of each lobe, which sum to at most 1 per channel.
        struct attenuations
        {
            float r{0.0f};
            math::vec3 tt{};
            math::vec3 trt{};
            math::vec3 multiple{};
        };

        attenuations attenuate(const hair_shading_params& params, float cos_viewer)
        {
            const math::vec3 color{saturate(params.color.x), saturate(params.color.y), saturate(params.color.z)};
            const float fresnel = schlick(cos_viewer);
            const float transmitted = (1.0f - fresnel) * (1.0f - fresnel);
            const math::vec3 tt = color * transmitted;
            const math::vec3 trt = color * color * (transmitted * fresnel);
            const math::vec3 left = math::vec3{1.0f, 1.0f, 1.0f} - tt - trt - math::vec3{fresnel, fresnel, fresnel};
            const math::vec3 kept{std::max(left.x, 0.0f), std::max(left.y, 0.0f), std::max(left.z, 0.0f)};
            // The share of what enters the fibre that scatters on among the fibres leaves the lobes through it
            // and comes out spread evenly, through a fibre more.
            const float share = saturate(params.multiple_scattering);
            attenuations a;
            a.r = fresnel;
            a.tt = tt * (1.0f - share);
            a.trt = trt * (1.0f - share);
            a.multiple = (tt + trt + kept) * color * share;
            return a;
        }
    } // namespace

    hair_lobes hair_scattering(const hair_shading_params& params,
                               const math::vec3& tangent,
                               const math::vec3& to_viewer,
                               const math::vec3& to_light)
    {
        const math::vec3 t = safe_normalize(tangent, math::vec3{0.0f, 0.0f, 1.0f});
        const math::vec3 v = safe_normalize(to_viewer, math::vec3{1.0f, 0.0f, 0.0f});
        const math::vec3 l = safe_normalize(to_light, math::vec3{1.0f, 0.0f, 0.0f});

        const float sin_i = std::clamp(math::dot(t, l), -1.0f, 1.0f);
        const float sin_o = std::clamp(math::dot(t, v), -1.0f, 1.0f);
        const float cos_i = std::sqrt(std::max(1.0f - sin_i * sin_i, 0.0f));
        const float cos_o = std::sqrt(std::max(1.0f - sin_o * sin_o, 0.0f));
        const float theta_i = std::asin(sin_i);
        const float theta_o = std::asin(sin_o);

        // The azimuth between the two directions' projections onto the plane normal to the fibre; a direction
        // along the fibre has none, and is taken as facing the other.
        const math::vec3 lp = l - t * sin_i;
        const math::vec3 vp = v - t * sin_o;
        const float projected = math::length(lp) * math::length(vp);
        const float cos_phi = projected > 1e-6f ? std::clamp(math::dot(lp, vp) / projected, -1.0f, 1.0f) : 1.0f;
        const float cos_half_phi = std::sqrt(saturate(0.5f + 0.5f * cos_phi));
        const float sin2_half_phi = saturate(0.5f - 0.5f * cos_phi);

        const float roughness = std::clamp(params.roughness, hair_min_roughness, 1.0f);
        const float beta_r = std::max(roughness * roughness, k_min_width);
        const float beta_tt = std::max(beta_r * 0.5f, k_min_width);
        const float beta_trt = beta_r * 2.0f;
        const float tilt = params.cuticle_tilt;

        const attenuations a = attenuate(params, cos_o);

        // R and TRT: cos(φ / 2) / 4 integrates to 1 over φ in [-π, π].
        const float n_reflect = cos_half_phi * 0.25f;
        // TT: sin^{2k}(φ / 2) integrates to 2 √π Γ(k + ½) / Γ(k + 1) over φ, and √(k + ¼) is a lower bound of
        // Γ(k + 1) / Γ(k + ½), so the lobe integrates to just under 1.
        const float k = std::clamp(0.5f / (roughness * roughness), 1.0f, 64.0f);
        const float n_transmit =
            std::pow(sin2_half_phi, k) * std::sqrt(k + 0.25f) / (2.0f * std::sqrt(std::numbers::pi_v<float>));

        hair_lobes lobes;
        const float m_r = longitudinal(theta_i, theta_o, -tilt, beta_r);
        const float m_tt = longitudinal(theta_i, theta_o, tilt * 0.5f, beta_tt);
        const float m_trt = longitudinal(theta_i, theta_o, tilt * 1.5f, beta_trt);
        const float r = a.r * m_r * n_reflect * cos_i;
        lobes.r = math::vec3{r, r, r};
        lobes.tt = a.tt * (m_tt * n_transmit * cos_i);
        lobes.trt = a.trt * (m_trt * n_reflect * cos_i);
        // Spread evenly: cos θi over θi in [-π/2, π/2] and φ in [-π, π], against dω = cos θi dθi dφ,
        // integrates to π².
        const float pi = std::numbers::pi_v<float>;
        lobes.multiple = a.multiple * (cos_i / (pi * pi));
        return lobes;
    }

    math::vec3 hair_ambient_albedo(const hair_shading_params& params, float sin_viewer)
    {
        const float s = std::clamp(sin_viewer, -1.0f, 1.0f);
        const attenuations a = attenuate(params, std::sqrt(std::max(1.0f - s * s, 0.0f)));
        return math::vec3{a.r, a.r, a.r} + a.tt + a.trt + a.multiple;
    }
} // namespace rendering_engine
