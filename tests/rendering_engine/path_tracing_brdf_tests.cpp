// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <string>
#include <vector>

#include <core/math/constants.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/lighting/path_tracing_brdf.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace re = rendering_engine;
    namespace gpu = rendering_engine::gpu;
    using core::math::vec3;

    // The fractional part of a low-discrepancy sequence's i-th term along
    // one of three axes (the R3 sequence of Roberts 2018).
    float sequence(uint32_t i, int axis)
    {
        constexpr double alphas[3] = {0.8191725133961645, 0.6710436067037893, 0.5497004779019703};
        const double value = 0.5 + alphas[axis] * static_cast<double>(i);
        return static_cast<float>(value - std::floor(value));
    }

    vec3 view_at(float cosine)
    {
        return {std::sqrt(1.0f - cosine * cosine), 0.0f, cosine};
    }

    // The material's directional albedo seen from v, estimated by sampling it.
    vec3 sampled_albedo(const re::path_tracing_material& m, const vec3& v, uint32_t count)
    {
        vec3 sum{0.0f};
        for (uint32_t i = 0; i < count; ++i)
        {
            const re::path_tracing_sample s =
                re::sample_path_tracing_bsdf(m, v, sequence(i, 0), sequence(i, 1), sequence(i, 2));
            if (s.pdf > 0.0f)
            {
                sum += s.weight;
            }
        }
        return sum / static_cast<float>(count);
    }

    // The same albedo integrated over the whole sphere of directions, by a
    // uniform grid of them, independent of the sampler and its density.
    vec3 integrated_albedo(const re::path_tracing_material& m, const vec3& v, uint32_t steps)
    {
        vec3 sum{0.0f};
        const float d_cos = 2.0f / static_cast<float>(steps);
        const float d_phi = core::math::two_pi / static_cast<float>(2 * steps);
        for (uint32_t a = 0; a < steps; ++a)
        {
            const float z = -1.0f + (static_cast<float>(a) + 0.5f) * d_cos;
            const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
            for (uint32_t b = 0; b < 2 * steps; ++b)
            {
                const float phi = (static_cast<float>(b) + 0.5f) * d_phi;
                sum += re::path_tracing_bsdf(m, v, vec3{r * std::cos(phi), r * std::sin(phi), z});
            }
        }
        return sum * (d_cos * d_phi);
    }

    std::vector<re::path_tracing_material> materials()
    {
        std::vector<re::path_tracing_material> list;
        re::path_tracing_material plastic{};
        plastic.base_color = vec3{0.9f, 0.6f, 0.3f};
        list.push_back(plastic);

        re::path_tracing_material white{};
        white.base_color = vec3{1.0f};
        white.roughness = 1.0f;
        list.push_back(white);

        re::path_tracing_material metal{};
        metal.base_color = vec3{1.0f, 0.8f, 0.5f};
        metal.metalness = 1.0f;
        metal.roughness = 0.3f;
        list.push_back(metal);

        re::path_tracing_material coated{};
        coated.base_color = vec3{1.0f};
        coated.roughness = 0.6f;
        coated.clearcoat = 1.0f;
        coated.clearcoat_roughness = 0.1f;
        list.push_back(coated);

        re::path_tracing_material cloth{};
        cloth.base_color = vec3{1.0f};
        cloth.roughness = 0.9f;
        cloth.sheen_color = vec3{1.0f, 0.8f, 0.8f};
        cloth.sheen_roughness = 0.5f;
        list.push_back(cloth);

        re::path_tracing_material glass{};
        glass.base_color = vec3{1.0f};
        glass.roughness = 0.2f;
        glass.transmission = 1.0f;
        list.push_back(glass);
        return list;
    }
} // namespace

TEST_CASE("path tracing brdf: a white lambertian surface reflects all of what reaches it")
{
    re::path_tracing_material lambert{};
    lambert.base_color = vec3{1.0f};
    lambert.dielectric_f0 = vec3{0.0f};
    lambert.specular_weight = 0.0f;
    for (const float cosine : {1.0f, 0.5f, 0.1f})
    {
        CAPTURE(cosine);
        const vec3 albedo = sampled_albedo(lambert, view_at(cosine), 4096);
        CHECK(albedo.x == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(albedo.y == doctest::Approx(1.0f).epsilon(1e-4));
    }
}

TEST_CASE("path tracing brdf: a smooth white metal reflects all of what reaches it")
{
    re::path_tracing_material mirror{};
    mirror.base_color = vec3{1.0f};
    mirror.metalness = 1.0f;
    mirror.roughness = 0.0f;
    for (const float cosine : {1.0f, 0.7f, 0.3f})
    {
        CAPTURE(cosine);
        const vec3 albedo = sampled_albedo(mirror, view_at(cosine), 4096);
        CHECK(albedo.x == doctest::Approx(1.0f).epsilon(0.01));
    }
}

TEST_CASE("path tracing brdf: no surface reflects more than reaches it")
{
    const std::vector<re::path_tracing_material> list = materials();
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        for (const float cosine : {1.0f, 0.6f, 0.2f, 0.05f})
        {
            CAPTURE(i);
            CAPTURE(cosine);
            const vec3 albedo = sampled_albedo(list[i], view_at(cosine), 16384);
            CHECK(albedo.x <= 1.01f);
            CHECK(albedo.y <= 1.01f);
            CHECK(albedo.z <= 1.01f);
            CHECK(albedo.x >= 0.0f);
        }
    }
}

TEST_CASE("path tracing brdf: the sampler's density is the density it reports")
{
    // Sampling weighted by the reported density and integrating the
    // scattering over the sphere estimate the same albedo only when the
    // two agree.
    const std::vector<re::path_tracing_material> list = materials();
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        for (const float cosine : {0.9f, 0.4f})
        {
            CAPTURE(i);
            CAPTURE(cosine);
            const vec3 v = view_at(cosine);
            const vec3 sampled = sampled_albedo(list[i], v, 65536);
            const vec3 integrated = integrated_albedo(list[i], v, 512);
            CHECK(sampled.y == doctest::Approx(integrated.y).epsilon(0.03));
        }
    }

    for (const re::path_tracing_material& m : list)
    {
        const vec3 v = view_at(0.7f);
        for (uint32_t i = 0; i < 256; ++i)
        {
            const re::path_tracing_sample s =
                re::sample_path_tracing_bsdf(m, v, sequence(i, 0), sequence(i, 1), sequence(i, 2));
            if (s.pdf <= 0.0f)
            {
                continue;
            }
            CHECK(re::path_tracing_pdf(m, v, s.direction) == doctest::Approx(s.pdf).epsilon(1e-4));
            const vec3 expected = re::path_tracing_bsdf(m, v, s.direction) / s.pdf;
            CHECK(s.weight.y == doctest::Approx(expected.y).epsilon(1e-4));
        }
    }
}

TEST_CASE("path tracing brdf: the reflection is the same either way along a path")
{
    const std::vector<re::path_tracing_material> list = materials();
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        for (uint32_t k = 0; k < 64; ++k)
        {
            const float z1 = 0.05f + 0.9f * sequence(k, 0);
            const float z2 = 0.05f + 0.9f * sequence(k, 1);
            const float phi = core::math::two_pi * sequence(k, 2);
            const vec3 v = view_at(z1);
            const float r2 = std::sqrt(1.0f - z2 * z2);
            const vec3 l{r2 * std::cos(phi), r2 * std::sin(phi), z2};
            // The scattering without its cosine is symmetric.
            const vec3 forward = re::path_tracing_bsdf(list[i], v, l) / l.z;
            const vec3 backward = re::path_tracing_bsdf(list[i], l, v) / v.z;
            CAPTURE(i);
            CAPTURE(k);
            CHECK(forward.x == doctest::Approx(backward.x).epsilon(1e-4));
            CHECK(forward.z == doctest::Approx(backward.z).epsilon(1e-4));
        }
    }
}

TEST_CASE("path tracing brdf: nothing scatters from below the surface, and only a transmissive one lets light through")
{
    re::path_tracing_material opaque{};
    const vec3 below{0.0f, 0.3f, -0.95f};
    CHECK(re::path_tracing_bsdf(opaque, view_at(0.5f), below).y == 0.0f);
    CHECK(re::path_tracing_bsdf(opaque, below, view_at(0.5f)).y == 0.0f);
    CHECK(re::sample_path_tracing_bsdf(opaque, below, 0.5f, 0.5f, 0.5f).pdf == 0.0f);

    re::path_tracing_material glass{};
    glass.transmission = 1.0f;
    glass.roughness = 0.3f;
    // Straight through along the mirrored reflection.
    const vec3 v = view_at(0.8f);
    CHECK(re::path_tracing_bsdf(glass, v, vec3{-v.x, -v.y, -v.z}).y > 0.0f);
}

TEST_CASE("path tracing brdf: the shader include compiles to SPIR-V and DXIL" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const std::string source = "#include \"include/path_tracing_brdf.hlsli\"\n"
                               "[[vk::binding(0, 0)]] RWStructuredBuffer<float4> results;\n"
                               "[numthreads(64, 1, 1)]\n"
                               "void cs_main(uint3 id : SV_DispatchThreadID)\n"
                               "{\n"
                               "    path_tracing_material m = path_tracing_default_material();\n"
                               "    m.clearcoat = 0.5;\n"
                               "    m.transmission = 0.25;\n"
                               "    float3 v = normalize(float3(0.3, 0.1, 0.9));\n"
                               "    float u = float(id.x) / 64.0;\n"
                               "    path_tracing_sample s = sample_path_tracing_bsdf(m, v, u, 1.0 - u, 0.5 * u);\n"
                               "    float3 f = path_tracing_bsdf(m, v, s.direction);\n"
                               "    results[id.x] = float4(s.weight + f, path_tracing_pdf(m, v, s.direction));\n"
                               "}\n";
    gpu::shader_compile_options options;
    options.name = "path_tracing_brdf_check.hlsl";
    for (const gpu::shader_target target : {gpu::shader_target::spirv, gpu::shader_target::dxil})
    {
        CAPTURE(static_cast<int>(target));
        CHECK_FALSE(gpu::compile_hlsl(source, gpu::shader_stage::compute, options, target).empty());
    }
}
