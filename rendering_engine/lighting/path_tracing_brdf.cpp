// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/path_tracing_brdf.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace
{
    using core::math::vec3;
    using rendering_engine::path_tracing_material;

    constexpr float clearcoat_f0 = 0.04f;
    // The smallest sheen roughness drawn (shaders/include/sheen.hlsli).
    constexpr float min_sheen_roughness = 0.07f;

    float luminance(const vec3& c) noexcept
    {
        return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    }

    float max_component(const vec3& c) noexcept
    {
        return std::max(c.x, std::max(c.y, c.z));
    }

    float alpha_of(float roughness) noexcept
    {
        const float r = std::max(roughness, rendering_engine::path_tracing_min_roughness);
        return r * r;
    }

    float schlick_weight(float cosine) noexcept
    {
        const float m = std::clamp(1.0f - cosine, 0.0f, 1.0f);
        const float m2 = m * m;
        return m2 * m2 * m;
    }

    vec3 fresnel(const vec3& f0, float f90, float cosine) noexcept
    {
        return f0 + (vec3{f90} - f0) * schlick_weight(cosine);
    }

    float fresnel_scalar(float f0, float f90, float cosine) noexcept
    {
        return f0 + (f90 - f0) * schlick_weight(cosine);
    }

    // GGX's distribution of normals at h, in the shading frame.
    float ggx_d(const vec3& h, float alpha) noexcept
    {
        if (h.z <= 0.0f)
        {
            return 0.0f;
        }
        const float a2 = alpha * alpha;
        const float d = h.z * h.z * (a2 - 1.0f) + 1.0f;
        return a2 / (core::math::pi * d * d);
    }

    // Smith's Lambda for GGX, seen along w.
    float ggx_lambda(const vec3& w, float alpha) noexcept
    {
        const float z2 = w.z * w.z;
        if (z2 <= 0.0f)
        {
            return 0.0f;
        }
        const float tan2 = std::max(1.0f - z2, 0.0f) / z2;
        return 0.5f * (std::sqrt(1.0f + alpha * alpha * tan2) - 1.0f);
    }

    float ggx_g1(const vec3& w, float alpha) noexcept
    {
        return 1.0f / (1.0f + ggx_lambda(w, alpha));
    }

    float ggx_g2(const vec3& v, const vec3& l, float alpha) noexcept
    {
        return 1.0f / (1.0f + ggx_lambda(v, alpha) + ggx_lambda(l, alpha));
    }

    // The GGX reflection lobe without its Fresnel, D G2 / (4 n.v n.l),
    // from v to l, both above the surface.
    float ggx_lobe(const vec3& v, const vec3& l, float alpha) noexcept
    {
        const vec3 h = core::math::normalize(v + l);
        return ggx_d(h, alpha) * ggx_g2(v, l, alpha) / (4.0f * v.z * l.z);
    }

    // The density of reflecting v to l through a normal sampled from GGX's
    // distribution of visible normals: D_v(h) / (4 v.h).
    float ggx_pdf(const vec3& v, const vec3& l, float alpha) noexcept
    {
        if (l.z <= 0.0f)
        {
            return 0.0f;
        }
        const vec3 h = core::math::normalize(v + l);
        return ggx_g1(v, alpha) * ggx_d(h, alpha) / (4.0f * v.z);
    }

    // A visible normal of GGX seen from v (Heitz 2018, "Sampling the GGX
    // Distribution of Visible Normals").
    vec3 sample_ggx_visible_normal(const vec3& v, float alpha, float u1, float u2) noexcept
    {
        const vec3 vh = core::math::normalize(vec3{alpha * v.x, alpha * v.y, v.z});
        const float length2 = vh.x * vh.x + vh.y * vh.y;
        const vec3 t1 = length2 > 0.0f ? vec3{-vh.y, vh.x, 0.0f} / std::sqrt(length2) : vec3{1.0f, 0.0f, 0.0f};
        const vec3 t2 = core::math::cross(vh, t1);
        const float r = std::sqrt(u1);
        const float phi = core::math::two_pi * u2;
        const float p1 = r * std::cos(phi);
        const float s = 0.5f * (1.0f + vh.z);
        const float p2 = (1.0f - s) * std::sqrt(std::max(1.0f - p1 * p1, 0.0f)) + s * r * std::sin(phi);
        const vec3 nh = t1 * p1 + t2 * p2 + vh * std::sqrt(std::max(1.0f - p1 * p1 - p2 * p2, 0.0f));
        return core::math::normalize(vec3{alpha * nh.x, alpha * nh.y, std::max(nh.z, 0.0f)});
    }

    vec3 reflect_about(const vec3& v, const vec3& h) noexcept
    {
        return h * (2.0f * core::math::dot(v, h)) - v;
    }

    vec3 sample_cosine(float u1, float u2) noexcept
    {
        const float r = std::sqrt(u1);
        const float phi = core::math::two_pi * u2;
        return {r * std::cos(phi), r * std::sin(phi), std::sqrt(std::max(1.0f - u1, 0.0f))};
    }

    // The Charlie sheen distribution (Estevez and Kulla 2017) at n.h.
    float charlie_d(float n_dot_h, float roughness) noexcept
    {
        const float r = std::max(roughness, min_sheen_roughness);
        const float alpha = r * r;
        const float inverse = 1.0f / alpha;
        const float sin2 = std::max(1.0f - n_dot_h * n_dot_h, 0.0f);
        return (2.0f + inverse) * std::pow(sin2, inverse * 0.5f) / core::math::two_pi;
    }

    // Neubelt and Pettineo's sheen visibility, the 1 / (4 n.l n.v) folded in.
    float neubelt_v(float n_dot_l, float n_dot_v) noexcept
    {
        return 1.0f / (4.0f * (n_dot_l + n_dot_v - n_dot_l * n_dot_v));
    }

    struct layer_terms
    {
        vec3 f0;
        float f90;
        // How much of the base the sheen leaves, and the sheen's strength.
        float sheen;
    };

    layer_terms terms_of(const path_tracing_material& m) noexcept
    {
        const float metal = std::clamp(m.metalness, 0.0f, 1.0f);
        const float weight = std::clamp(m.specular_weight, 0.0f, 1.0f);
        const vec3 dielectric = m.dielectric_f0 * weight;
        layer_terms terms{};
        terms.f0 = dielectric + (m.base_color - dielectric) * metal;
        terms.f90 = weight + (1.0f - weight) * metal;
        terms.sheen = std::clamp(max_component(m.sheen_color), 0.0f, 1.0f);
        return terms;
    }

    // The probabilities the sampler picks each lobe with, seen from v: the
    // clear coat, the sheen, the base's specular, its diffuse and its
    // transmission, summing to 1.
    struct lobe_weights
    {
        float clearcoat;
        float sheen;
        float specular;
        float diffuse;
        float transmission;
    };

    lobe_weights weights_of(const path_tracing_material& m, const layer_terms& terms, const vec3& v) noexcept
    {
        const float coat = std::clamp(m.clearcoat, 0.0f, 1.0f) * fresnel_scalar(clearcoat_f0, 1.0f, v.z);
        const float through = 1.0f - coat;
        const float base = through * (1.0f - terms.sheen);
        const float specular = luminance(fresnel(terms.f0, terms.f90, v.z));
        const float dielectric =
            (1.0f - std::clamp(m.metalness, 0.0f, 1.0f)) * luminance(m.base_color) * std::max(1.0f - specular, 0.0f);
        const float transmission = std::clamp(m.transmission, 0.0f, 1.0f);
        lobe_weights weights{coat,
                             through * terms.sheen,
                             base * specular,
                             base * dielectric * (1.0f - transmission),
                             base * dielectric * transmission};
        const float total =
            weights.clearcoat + weights.sheen + weights.specular + weights.diffuse + weights.transmission;
        if (total <= 0.0f)
        {
            return {0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        }
        weights.clearcoat /= total;
        weights.sheen /= total;
        weights.specular /= total;
        weights.diffuse /= total;
        weights.transmission /= total;
        return weights;
    }
} // namespace

namespace rendering_engine
{
    core::math::vec3
    path_tracing_bsdf(const path_tracing_material& m, const core::math::vec3& v, const core::math::vec3& l) noexcept
    {
        if (v.z <= 0.0f || l.z == 0.0f)
        {
            return vec3{0.0f};
        }
        const layer_terms terms = terms_of(m);
        const float clearcoat = std::clamp(m.clearcoat, 0.0f, 1.0f);
        const float metal = std::clamp(m.metalness, 0.0f, 1.0f);
        const float alpha = alpha_of(m.roughness);
        const vec3 base_color = m.base_color;

        if (l.z < 0.0f)
        {
            // Through a thin wall: the specular lobe mirrored through the
            // surface, of what the dielectric does not reflect.
            const vec3 mirrored{l.x, l.y, -l.z};
            const vec3 h = core::math::normalize(v + mirrored);
            const vec3 not_reflected = vec3{1.0f} - fresnel(terms.f0, terms.f90, core::math::dot(v, h));
            const float through = (1.0f - clearcoat * fresnel_scalar(clearcoat_f0, 1.0f, v.z)) *
                                  (1.0f - clearcoat * fresnel_scalar(clearcoat_f0, 1.0f, mirrored.z));
            const vec3 transmitted =
                base_color * not_reflected *
                ((1.0f - metal) * std::clamp(m.transmission, 0.0f, 1.0f) * ggx_lobe(v, mirrored, alpha));
            return transmitted * (through * (1.0f - terms.sheen) * mirrored.z);
        }

        const vec3 h = core::math::normalize(v + l);
        const float v_dot_h = core::math::dot(v, h);

        const float coat =
            clearcoat * fresnel_scalar(clearcoat_f0, 1.0f, v_dot_h) * ggx_lobe(v, l, alpha_of(m.clearcoat_roughness));
        const float through = (1.0f - clearcoat * fresnel_scalar(clearcoat_f0, 1.0f, v.z)) *
                              (1.0f - clearcoat * fresnel_scalar(clearcoat_f0, 1.0f, l.z));

        const vec3 sheen = m.sheen_color * (charlie_d(h.z, m.sheen_roughness) * neubelt_v(l.z, v.z));

        const vec3 f = fresnel(terms.f0, terms.f90, v_dot_h);
        const vec3 specular = f * ggx_lobe(v, l, alpha);
        // The diffuse lobe takes what the specular leaves on the way in and on
        // the way out, which keeps it reciprocal and under what the specular
        // leaves at any angle.
        const vec3 diffuse = base_color * (vec3{1.0f} - fresnel(terms.f0, terms.f90, v.z)) *
                             (vec3{1.0f} - fresnel(terms.f0, terms.f90, l.z)) *
                             ((1.0f - metal) * (1.0f - std::clamp(m.transmission, 0.0f, 1.0f)) / core::math::pi);

        const vec3 base = sheen + (specular + diffuse) * (1.0f - terms.sheen);
        return (vec3{coat} + base * through) * l.z;
    }

    float
    path_tracing_pdf(const path_tracing_material& m, const core::math::vec3& v, const core::math::vec3& l) noexcept
    {
        if (v.z <= 0.0f || l.z == 0.0f)
        {
            return 0.0f;
        }
        const layer_terms terms = terms_of(m);
        const lobe_weights weights = weights_of(m, terms, v);
        if (l.z < 0.0f)
        {
            return weights.transmission * ggx_pdf(v, vec3{l.x, l.y, -l.z}, alpha_of(m.roughness));
        }
        return weights.clearcoat * ggx_pdf(v, l, alpha_of(m.clearcoat_roughness)) +
               weights.specular * ggx_pdf(v, l, alpha_of(m.roughness)) +
               (weights.sheen + weights.diffuse) * l.z / core::math::pi;
    }

    path_tracing_sample sample_path_tracing_bsdf(
        const path_tracing_material& m, const core::math::vec3& v, float lobe, float u1, float u2) noexcept
    {
        path_tracing_sample sample{};
        if (v.z <= 0.0f)
        {
            return sample;
        }
        const lobe_weights weights = weights_of(m, terms_of(m), v);
        // The lobes in the order their probabilities are laid along [0, 1).
        vec3 l{};
        bool transmitted = false;
        const float clearcoat_end = weights.clearcoat;
        const float specular_end = clearcoat_end + weights.specular;
        const float transmission_end = specular_end + weights.transmission;
        if (lobe < clearcoat_end)
        {
            l = reflect_about(v, sample_ggx_visible_normal(v, alpha_of(m.clearcoat_roughness), u1, u2));
        }
        else if (lobe < specular_end)
        {
            l = reflect_about(v, sample_ggx_visible_normal(v, alpha_of(m.roughness), u1, u2));
        }
        else if (lobe < transmission_end)
        {
            const vec3 reflected = reflect_about(v, sample_ggx_visible_normal(v, alpha_of(m.roughness), u1, u2));
            l = vec3{reflected.x, reflected.y, -reflected.z};
            transmitted = true;
        }
        else
        {
            // The diffuse lobe and the sheen are both sampled by the cosine.
            l = sample_cosine(u1, u2);
        }
        // A reflection that fell below the surface, or a transmission above
        // it, is no sample.
        if (transmitted ? l.z >= 0.0f : l.z <= 0.0f)
        {
            return sample;
        }
        const float pdf = path_tracing_pdf(m, v, l);
        if (!(pdf > 0.0f) || !std::isfinite(pdf))
        {
            return sample;
        }
        sample.direction = l;
        sample.pdf = pdf;
        sample.weight = path_tracing_bsdf(m, v, l) / pdf;
        return sample;
    }
} // namespace rendering_engine
