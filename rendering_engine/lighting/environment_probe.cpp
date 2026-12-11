// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/environment_probe.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <core/math/half.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace math = core::math;
    namespace gpu = rendering_engine::gpu;

    // Resolution of the cosine-convolved diffuse cube. Irradiance varies
    // slowly across direction, so a small cube captures it without visible
    // banding once bilinearly filtered.
    constexpr uint32_t irradiance_size = 16;

    // Resolution and sample count of the split-sum BRDF table. The table
    // is smooth in both axes, so a modest grid with importance sampling
    // converges cleanly. The GPU kernel (shaders/passes/ibl_brdf_lut.hlsl)
    // fills a table of this side, its SIZE.
    constexpr uint32_t brdf_size = 64;
    constexpr uint32_t brdf_samples = 1024;

    // Hemisphere step counts for the diffuse convolution. The product is
    // the per-output-texel sample budget.
    constexpr uint32_t irradiance_phi_steps = 48;
    constexpr uint32_t irradiance_theta_steps = 12;

    // The direction a cube-map texel faces, given a face index in
    // @c gpu::cube_face order and face-local UV in [0, 1]. The inverse of
    // @ref select_face, using the Vulkan cube-map major-axis convention so
    // the CPU convolution and the GPU sampler agree on orientation.
    math::vec3 dir_for_face_uv(int face, float u, float v)
    {
        const float sc = 2.0f * u - 1.0f;
        const float tc = 2.0f * v - 1.0f;
        switch (face)
        {
        case 0:
            return math::normalize(math::vec3{1.0f, -tc, -sc}); // +X
        case 1:
            return math::normalize(math::vec3{-1.0f, -tc, sc}); // -X
        case 2:
            return math::normalize(math::vec3{sc, 1.0f, tc}); // +Y
        case 3:
            return math::normalize(math::vec3{sc, -1.0f, -tc}); // -Y
        case 4:
            return math::normalize(math::vec3{sc, -tc, 1.0f}); // +Z
        default:
            return math::normalize(math::vec3{-sc, -tc, -1.0f}); // -Z
        }
    }

    struct face_sample
    {
        int face;
        float u;
        float v;
    };

    // The cube face and face-local UV a direction maps to — the Vulkan
    // cube-map selection rule, matching @ref dir_for_face_uv.
    face_sample select_face(const math::vec3& dir)
    {
        const float ax = std::fabs(dir.x);
        const float ay = std::fabs(dir.y);
        const float az = std::fabs(dir.z);

        int face = 0;
        float sc = 0.0f;
        float tc = 0.0f;
        float ma = 1.0f;

        if (ax >= ay && ax >= az)
        {
            ma = ax;
            if (dir.x > 0.0f)
            {
                face = 0;
                sc = -dir.z;
                tc = -dir.y;
            }
            else
            {
                face = 1;
                sc = dir.z;
                tc = -dir.y;
            }
        }
        else if (ay >= ax && ay >= az)
        {
            ma = ay;
            if (dir.y > 0.0f)
            {
                face = 2;
                sc = dir.x;
                tc = dir.z;
            }
            else
            {
                face = 3;
                sc = dir.x;
                tc = -dir.z;
            }
        }
        else
        {
            ma = az;
            if (dir.z > 0.0f)
            {
                face = 4;
                sc = dir.x;
                tc = -dir.y;
            }
            else
            {
                face = 5;
                sc = -dir.x;
                tc = -dir.y;
            }
        }

        face_sample result{};
        result.face = face;
        result.u = 0.5f * (sc / ma + 1.0f);
        result.v = 0.5f * (tc / ma + 1.0f);
        return result;
    }

    // Nearest-texel lookup into the in-memory float cube faces. The
    // convolutions average many samples, so point sampling is sufficient
    // and keeps the inner loop branch-free.
    math::vec3 sample_cube(const std::array<std::vector<float>, 6>& faces, uint32_t size, const math::vec3& dir)
    {
        const face_sample fs = select_face(dir);
        const auto clamp_index = [size](float coord)
        {
            int i = static_cast<int>(coord * static_cast<float>(size));
            return static_cast<uint32_t>(std::clamp(i, 0, static_cast<int>(size) - 1));
        };
        const uint32_t x = clamp_index(fs.u);
        const uint32_t y = clamp_index(fs.v);
        const float* texel = &faces[static_cast<size_t>(fs.face)][(static_cast<size_t>(y) * size + x) * 4];
        return math::vec3{texel[0], texel[1], texel[2]};
    }

    // Van der Corput radical inverse — the second Hammersley coordinate.
    float radical_inverse(uint32_t bits)
    {
        bits = (bits << 16u) | (bits >> 16u);
        bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
        bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
        bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
        bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
        return static_cast<float>(bits) * 2.3283064365386963e-10f; // / 2^32
    }

    math::vec2 hammersley(uint32_t i, uint32_t n)
    {
        return math::vec2{static_cast<float>(i) / static_cast<float>(n), radical_inverse(i)};
    }

    // Sample the GGX lobe around +Z (tangent space) for a given roughness.
    math::vec3 importance_sample_ggx(const math::vec2& xi, float roughness)
    {
        const float a = roughness * roughness;
        const float phi = math::two_pi * xi.x;
        const float cos_theta = std::sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
        const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
        return math::vec3{std::cos(phi) * sin_theta, std::sin(phi) * sin_theta, cos_theta};
    }

    float geometry_schlick_ggx(float n_dot_x, float roughness)
    {
        // IBL geometry term uses k = a^2 / 2 (Karis), distinct from the
        // direct-lighting (r + 1)^2 / 8 mapping.
        const float a = roughness;
        const float k = (a * a) / 2.0f;
        return n_dot_x / (n_dot_x * (1.0f - k) + k);
    }

    float geometry_smith(float n_dot_v, float n_dot_l, float roughness)
    {
        return geometry_schlick_ggx(n_dot_v, roughness) * geometry_schlick_ggx(n_dot_l, roughness);
    }

    // The split-sum environment BRDF scale/bias at one (N·V, roughness).
    math::vec2 integrate_brdf(float n_dot_v, float roughness)
    {
        const math::vec3 v{std::sqrt(std::max(0.0f, 1.0f - n_dot_v * n_dot_v)), 0.0f, n_dot_v};
        float scale = 0.0f;
        float bias = 0.0f;
        for (uint32_t i = 0; i < brdf_samples; ++i)
        {
            const math::vec2 xi = hammersley(i, brdf_samples);
            const math::vec3 h = importance_sample_ggx(xi, roughness); // around +Z
            const float v_dot_h = std::max(0.0f, math::dot(v, h));
            const math::vec3 l = h * (2.0f * v_dot_h) - v; // reflect(-V, H)
            const float n_dot_l = std::max(0.0f, l.z);
            const float n_dot_h = std::max(0.0f, h.z);
            if (n_dot_l > 0.0f)
            {
                const float g = geometry_smith(n_dot_v, n_dot_l, roughness);
                const float g_vis = (g * v_dot_h) / (n_dot_h * n_dot_v);
                const float fc = std::pow(1.0f - v_dot_h, 5.0f);
                scale += (1.0f - fc) * g_vis;
                bias += fc * g_vis;
            }
        }
        return math::vec2{scale / static_cast<float>(brdf_samples), bias / static_cast<float>(brdf_samples)};
    }

    // The sheen lobe's terms, as shaders/include/sheen.hlsli has them: the
    // Charlie distribution at N.H for a perceptual roughness, whose alpha
    // is its square, and Neubelt's visibility.
    float sheen_distribution_charlie(float n_dot_h, float roughness)
    {
        const float alpha = roughness * roughness;
        const float inverse_alpha = 1.0f / alpha;
        const float sin2h = std::max(1.0f - n_dot_h * n_dot_h, 0.0078125f);
        return (2.0f + inverse_alpha) * std::pow(sin2h, inverse_alpha * 0.5f) / math::two_pi;
    }

    float sheen_visibility_neubelt(float n_dot_l, float n_dot_v)
    {
        return 1.0f / (4.0f * (n_dot_l + n_dot_v - n_dot_l * n_dot_v));
    }

    // The sheen's directional albedo, over light directions sampled
    // uniformly on the hemisphere, as the kernel samples them.
    float integrate_sheen_albedo(float n_dot_v, float roughness)
    {
        roughness = std::max(roughness, rendering_engine::sheen_min_roughness);
        const math::vec3 v{std::sqrt(std::max(0.0f, 1.0f - n_dot_v * n_dot_v)), 0.0f, n_dot_v};
        float albedo = 0.0f;
        for (uint32_t i = 0; i < brdf_samples; ++i)
        {
            const math::vec2 xi = hammersley(i, brdf_samples);
            const float cos_theta = 1.0f - xi.x;
            const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
            const float phi = math::two_pi * xi.y;
            const math::vec3 l{std::cos(phi) * sin_theta, std::sin(phi) * sin_theta, cos_theta};
            const math::vec3 h = math::normalize(v + l);
            albedo +=
                sheen_distribution_charlie(h.z, roughness) * sheen_visibility_neubelt(cos_theta, n_dot_v) * cos_theta;
        }
        // The uniform hemisphere's density is 1 / (2 pi).
        return std::min(albedo * math::two_pi / static_cast<float>(brdf_samples), 1.0f);
    }

    // sRGB -> linear for the 8-bit image constructor path.
    float srgb_to_linear(uint8_t channel)
    {
        const float c = static_cast<float>(channel) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }

    // RGBA float texels converted to the binary16 channels an
    // rgba16_float texture stores: the device uploads texels in the
    // texture's own format, byte for byte.
    std::vector<uint16_t> to_half_texels(const std::vector<float>& texels)
    {
        std::vector<uint16_t> halves(texels.size());
        std::transform(texels.begin(), texels.end(), halves.begin(), core::math::float_to_half);
        return halves;
    }

    // The GPU compute path's three kernels (shaders/passes/ibl_*.hlsl)
    // convolve the derived tables directly into storage images. Their
    // shared dir_for_face (shaders/include/ibl_common.hlsli) mirrors the CPU
    // @ref dir_for_face_uv so the hardware samplerCube and the written
    // cube agree on orientation.
} // namespace

core::math::vec3 rendering_engine::cube_face_direction(int face, float u, float v)
{
    return dir_for_face_uv(face, u, v);
}

core::math::vec2 rendering_engine::environment_brdf(float n_dot_v, float roughness)
{
    return integrate_brdf(n_dot_v, roughness);
}

float rendering_engine::sheen_albedo(float n_dot_v, float sheen_roughness)
{
    return integrate_sheen_albedo(n_dot_v, sheen_roughness);
}

namespace rendering_engine
{
    environment_probe::environment_probe(gpu::device& device,
                                         uint32_t face_size,
                                         const std::array<std::vector<float>, 6>& faces)
        : m_device(&device)
    {
        build(face_size, faces);
    }

    environment_probe::environment_probe(gpu::device& device, const std::array<assets::image, 6>& faces)
        : m_device(&device)
    {
        const uint32_t size = faces[0].get_width();
        std::array<std::vector<float>, 6> linear_faces{};
        for (size_t f = 0; f < 6; ++f)
        {
            const assets::image& image = faces[f];
            std::vector<float>& dst = linear_faces[f];
            dst.resize(static_cast<size_t>(size) * size * 4);
            for (uint32_t y = 0; y < size; ++y)
            {
                for (uint32_t x = 0; x < size; ++x)
                {
                    const assets::color texel = image.get_pixel(x, y);
                    float* out = &dst[(static_cast<size_t>(y) * size + x) * 4];
                    out[0] = srgb_to_linear(texel.r);
                    out[1] = srgb_to_linear(texel.g);
                    out[2] = srgb_to_linear(texel.b);
                    out[3] = 1.0f;
                }
            }
        }
        build(size, linear_faces);
    }

    environment_probe::~environment_probe()
    {
        auto& gpu = *m_device;
        if (m_brdf_lut.valid())
        {
            gpu.destroy(m_brdf_lut);
            m_brdf_lut = {};
        }
        if (m_irradiance.valid())
        {
            gpu.destroy(m_irradiance);
            m_irradiance = {};
        }
        if (m_prefiltered.valid())
        {
            gpu.destroy(m_prefiltered);
            m_prefiltered = {};
        }
        if (m_skybox.valid())
        {
            gpu.destroy(m_skybox);
            m_skybox = {};
        }
    }

    void environment_probe::build(uint32_t face_size, const std::array<std::vector<float>, 6>& faces)
    {
        upload_source(face_size, faces);

        auto& gpu = *m_device;
        if (plan_render_features(gpu).runs(render_feature::gpu_prefilter))
        {
            build_derived_gpu(face_size);
        }
        else
        {
            build_derived_cpu(face_size, faces);
        }
    }

    void environment_probe::upload_source(uint32_t face_size, const std::array<std::vector<float>, 6>& faces)
    {
        auto& gpu = *m_device;

        // Source skybox cube: HDR with a full mip chain. Mip 0 is the
        // sharp background sampled by the skybox pass; the GPU prefilter
        // reads coarser mips to suppress fireflies. clamp_edge avoids face
        // seams; trilinear filtering smooths sampling.
        gpu::texture_descriptor skybox_descriptor{};
        skybox_descriptor.dimension = gpu::texture_dimension::cube;
        skybox_descriptor.format = gpu::texture_format::rgba16_float;
        skybox_descriptor.width = face_size;
        skybox_descriptor.height = face_size;
        skybox_descriptor.mipmaps = true;
        skybox_descriptor.min_filter = gpu::filter_mode::linear;
        skybox_descriptor.mag_filter = gpu::filter_mode::linear;
        skybox_descriptor.mipmap_filter = gpu::mipmap_mode::linear;
        skybox_descriptor.address_u = gpu::address_mode::clamp_edge;
        skybox_descriptor.address_v = gpu::address_mode::clamp_edge;
        skybox_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_skybox = gpu.create_texture(skybox_descriptor);

        for (int face = 0; face < 6; ++face)
        {
            const std::vector<uint16_t> data = to_half_texels(faces[static_cast<size_t>(face)]);
            gpu.write_cube_face(
                m_skybox, static_cast<gpu::cube_face>(face), data.data(), data.size() * sizeof(uint16_t));
        }
        gpu.generate_mipmaps(m_skybox);
    }

    void environment_probe::build_derived_cpu(uint32_t face_size, const std::array<std::vector<float>, 6>& faces)
    {
        auto& gpu = *m_device;

        // Diffuse irradiance cube: each output texel integrates the source
        // over a cosine-weighted hemisphere about its direction.
        gpu::texture_descriptor irradiance_descriptor{};
        irradiance_descriptor.dimension = gpu::texture_dimension::cube;
        irradiance_descriptor.format = gpu::texture_format::rgba16_float;
        irradiance_descriptor.width = irradiance_size;
        irradiance_descriptor.height = irradiance_size;
        irradiance_descriptor.mipmaps = false;
        irradiance_descriptor.min_filter = gpu::filter_mode::linear;
        irradiance_descriptor.mag_filter = gpu::filter_mode::linear;
        irradiance_descriptor.mipmap_filter = gpu::mipmap_mode::none;
        irradiance_descriptor.address_u = gpu::address_mode::clamp_edge;
        irradiance_descriptor.address_v = gpu::address_mode::clamp_edge;
        irradiance_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_irradiance = gpu.create_texture(irradiance_descriptor);

        const float d_phi = math::two_pi / static_cast<float>(irradiance_phi_steps);
        const float d_theta = math::half_pi / static_cast<float>(irradiance_theta_steps);
        std::vector<float> irradiance_face(static_cast<size_t>(irradiance_size) * irradiance_size * 4);
        for (int face = 0; face < 6; ++face)
        {
            for (uint32_t y = 0; y < irradiance_size; ++y)
            {
                for (uint32_t x = 0; x < irradiance_size; ++x)
                {
                    const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(irradiance_size);
                    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(irradiance_size);
                    const math::vec3 normal = dir_for_face_uv(face, u, v);

                    // Build a tangent frame around the surface normal so the
                    // hemisphere samples can be rotated into world space.
                    math::vec3 up =
                        std::fabs(normal.z) < 0.999f ? math::vec3{0.0f, 0.0f, 1.0f} : math::vec3{1.0f, 0.0f, 0.0f};
                    const math::vec3 right = math::normalize(math::cross(up, normal));
                    up = math::cross(normal, right);

                    math::vec3 sum{0.0f, 0.0f, 0.0f};
                    float weight = 0.0f;
                    for (uint32_t p = 0; p < irradiance_phi_steps; ++p)
                    {
                        const float phi = static_cast<float>(p) * d_phi;
                        for (uint32_t t = 0; t < irradiance_theta_steps; ++t)
                        {
                            const float theta = (static_cast<float>(t) + 0.5f) * d_theta;
                            const float sin_theta = std::sin(theta);
                            const float cos_theta = std::cos(theta);
                            const math::vec3 tangent{sin_theta * std::cos(phi), sin_theta * std::sin(phi), cos_theta};
                            const math::vec3 sample_dir = right * tangent.x + up * tangent.y + normal * tangent.z;
                            sum += sample_cube(faces, face_size, sample_dir) * (cos_theta * sin_theta);
                            weight += 1.0f;
                        }
                    }
                    const math::vec3 irradiance = sum * (math::pi / std::max(weight, 1.0f));

                    float* out = &irradiance_face[(static_cast<size_t>(y) * irradiance_size + x) * 4];
                    out[0] = irradiance.x;
                    out[1] = irradiance.y;
                    out[2] = irradiance.z;
                    out[3] = 1.0f;
                }
            }
            const std::vector<uint16_t> irradiance_halves = to_half_texels(irradiance_face);
            gpu.write_cube_face(m_irradiance,
                                static_cast<gpu::cube_face>(face),
                                irradiance_halves.data(),
                                irradiance_halves.size() * sizeof(uint16_t));
        }

        // Environment BRDF look-up table: independent of the environment,
        // so it could be cached, but it is cheap enough to rebuild here.
        gpu::texture_descriptor brdf_descriptor{};
        brdf_descriptor.dimension = gpu::texture_dimension::d2;
        brdf_descriptor.format = gpu::texture_format::rgba16_float;
        brdf_descriptor.width = brdf_size;
        brdf_descriptor.height = brdf_size;
        brdf_descriptor.mipmaps = false;
        brdf_descriptor.min_filter = gpu::filter_mode::linear;
        brdf_descriptor.mag_filter = gpu::filter_mode::linear;
        brdf_descriptor.mipmap_filter = gpu::mipmap_mode::none;
        brdf_descriptor.address_u = gpu::address_mode::clamp_edge;
        brdf_descriptor.address_v = gpu::address_mode::clamp_edge;
        brdf_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_brdf_lut = gpu.create_texture(brdf_descriptor);

        std::vector<float> brdf_data(static_cast<size_t>(brdf_size) * brdf_size * 4);
        for (uint32_t y = 0; y < brdf_size; ++y)
        {
            // Roughness on the vertical axis, N·V on the horizontal — the
            // (u, v) the shader samples with (max(N·V, 0), roughness).
            const float roughness = (static_cast<float>(y) + 0.5f) / static_cast<float>(brdf_size);
            for (uint32_t x = 0; x < brdf_size; ++x)
            {
                const float n_dot_v = (static_cast<float>(x) + 0.5f) / static_cast<float>(brdf_size);
                const math::vec2 scale_bias = integrate_brdf(n_dot_v, roughness);
                float* out = &brdf_data[(static_cast<size_t>(y) * brdf_size + x) * 4];
                out[0] = scale_bias.x;
                out[1] = scale_bias.y;
                out[2] = 0.0f;
                out[3] = 1.0f;
            }
        }
        const std::vector<uint16_t> brdf_halves = to_half_texels(brdf_data);
        gpu.write_texture(m_brdf_lut, brdf_halves.data(), brdf_halves.size() * sizeof(uint16_t));

        LOG_INF("Built IBL environment on CPU (skybox %ux%u, irradiance %u, brdf %u)",
                face_size,
                face_size,
                irradiance_size,
                brdf_size);
    }

    void environment_probe::build_derived_gpu(uint32_t face_size)
    {
        auto& gpu = *m_device;

        // Temporaries are tracked so the whole convolution scaffold is
        // released once the tables are written; only the three textures
        // outlive this function.
        std::vector<gpu::shader_module> shaders;
        std::vector<gpu::pipeline> pipelines;
        std::vector<gpu::bind_group_layout> layouts;
        std::vector<gpu::bind_group> groups;
        std::vector<gpu::buffer> buffers;

        const auto make_compute = [&](const char* path, const gpu::bind_group_layout_descriptor& layout_desc)
        {
            gpu::shader_module_descriptor sd{};
            sd.stage = gpu::shader_stage::compute;
            sd.code = gpu::compile_library_shader(path, gpu::shader_stage::compute, {}, gpu.shader_code_target());
            const gpu::shader_module shader = gpu.create_shader_module(sd);
            shaders.push_back(shader);

            const gpu::bind_group_layout layout = gpu.create_bind_group_layout(layout_desc);
            layouts.push_back(layout);

            gpu::compute_pipeline_descriptor pd{};
            pd.compute_shader = shader;
            pd.bind_group_layouts.push_back(layout);
            const gpu::pipeline pipe = gpu.create_compute_pipeline(pd);
            pipelines.push_back(pipe);
            return std::pair<gpu::pipeline, gpu::bind_group_layout>{pipe, layout};
        };

        // Storage-capable cube/2D texture descriptor helper.
        const auto storage_texture = [&](gpu::texture_dimension dim, uint32_t size, bool mipmapped)
        {
            gpu::texture_descriptor td{};
            td.dimension = dim;
            td.format = gpu::texture_format::rgba16_float;
            td.width = size;
            td.height = size;
            td.mipmaps = mipmapped;
            td.usage |= gpu::texture_usage_storage;
            td.min_filter = gpu::filter_mode::linear;
            td.mag_filter = gpu::filter_mode::linear;
            td.mipmap_filter = mipmapped ? gpu::mipmap_mode::linear : gpu::mipmap_mode::none;
            td.address_u = gpu::address_mode::clamp_edge;
            td.address_v = gpu::address_mode::clamp_edge;
            td.address_w = gpu::address_mode::clamp_edge;
            return gpu.create_texture(td);
        };

        // Layout entry helpers. These layouts are only ever bound by
        // the compute pipelines above, so every entry declares the
        // compute stage (the Vulkan backend bakes it into the
        // descriptor-set layout).
        const auto sampler_entry = [](uint32_t binding)
        {
            gpu::bind_group_layout_entry e{binding, gpu::binding_kind::texture};
            e.stages = gpu::shader_stages_compute;
            return e;
        };
        const auto image_entry = [](uint32_t binding)
        {
            gpu::bind_group_layout_entry e{binding, gpu::binding_kind::storage_texture};
            e.storage_format = gpu::texture_format::rgba16_float;
            e.storage_access_mode = gpu::storage_access::write_only;
            e.stages = gpu::shader_stages_compute;
            return e;
        };
        const auto ubo_entry = [](uint32_t binding)
        {
            gpu::bind_group_layout_entry e{binding, gpu::binding_kind::uniform_buffer};
            e.stages = gpu::shader_stages_compute;
            return e;
        };

        gpu::bind_group_layout_descriptor irr_layout{};
        irr_layout.entries.push_back(sampler_entry(0));
        irr_layout.entries.push_back(image_entry(1));
        const auto [irr_pipe, irr_bgl] = make_compute("passes/ibl_irradiance.hlsl", irr_layout);

        gpu::bind_group_layout_descriptor pre_layout{};
        pre_layout.entries.push_back(sampler_entry(0));
        pre_layout.entries.push_back(image_entry(1));
        pre_layout.entries.push_back(ubo_entry(2));
        const auto [pre_pipe, pre_bgl] = make_compute("passes/ibl_prefilter.hlsl", pre_layout);

        gpu::bind_group_layout_descriptor brdf_layout{};
        brdf_layout.entries.push_back(image_entry(0));
        const auto [brdf_pipe, brdf_bgl] = make_compute("passes/ibl_brdf_lut.hlsl", brdf_layout);

        m_irradiance = storage_texture(gpu::texture_dimension::cube, irradiance_size, false);
        m_prefiltered = storage_texture(gpu::texture_dimension::cube, face_size, true);
        m_brdf_lut = storage_texture(gpu::texture_dimension::d2, brdf_size, false);
        // Allocate the prefiltered mip chain so each level can be bound as
        // an image; the compute pass overwrites every level afterwards.
        gpu.generate_mipmaps(m_prefiltered);

        const uint32_t prefilter_mips =
            1u + static_cast<uint32_t>(std::floor(std::log2(static_cast<float>(face_size))));

        const auto sampler_binding = [](uint32_t binding, gpu::texture tex)
        {
            gpu::binding_value v{};
            v.binding = binding;
            v.kind = gpu::binding_kind::texture;
            v.texture_value = tex;
            return v;
        };
        const auto image_binding = [](uint32_t binding, gpu::texture tex, uint32_t level)
        {
            gpu::binding_value v{};
            v.binding = binding;
            v.kind = gpu::binding_kind::storage_texture;
            v.texture_value = tex;
            v.storage_level = level;
            return v;
        };
        const auto ubo_binding = [](uint32_t binding, gpu::buffer buf)
        {
            gpu::binding_value v{};
            v.binding = binding;
            v.kind = gpu::binding_kind::uniform_buffer;
            v.buffer_value = buf;
            return v;
        };

        gpu::bind_group_descriptor irr_bg_desc{};
        irr_bg_desc.layout = irr_bgl;
        irr_bg_desc.entries.push_back(sampler_binding(0, m_skybox));
        irr_bg_desc.entries.push_back(image_binding(1, m_irradiance, 0));
        const gpu::bind_group irr_bg = gpu.create_bind_group(irr_bg_desc);
        groups.push_back(irr_bg);

        gpu::bind_group_descriptor brdf_bg_desc{};
        brdf_bg_desc.layout = brdf_bgl;
        brdf_bg_desc.entries.push_back(image_binding(0, m_brdf_lut, 0));
        const gpu::bind_group brdf_bg = gpu.create_bind_group(brdf_bg_desc);
        groups.push_back(brdf_bg);

        // One bind group + Params UBO per prefilter mip (roughness varies).
        std::vector<gpu::bind_group> prefilter_groups;
        std::vector<uint32_t> prefilter_sizes;
        for (uint32_t mip = 0; mip < prefilter_mips; ++mip)
        {
            const float roughness =
                prefilter_mips > 1 ? static_cast<float>(mip) / static_cast<float>(prefilter_mips - 1) : 0.0f;
            const std::array<float, 4> params{roughness, static_cast<float>(face_size), 0.0f, 0.0f};

            gpu::buffer_descriptor bd{};
            bd.size = sizeof(params);
            bd.usage = gpu::buffer_usage_uniform | gpu::buffer_usage_copy_dst;
            bd.hint = gpu::buffer_usage_hint::static_data;
            bd.initial_data = params.data();
            const gpu::buffer ubo = gpu.create_buffer(bd);
            buffers.push_back(ubo);

            gpu::bind_group_descriptor desc{};
            desc.layout = pre_bgl;
            desc.entries.push_back(sampler_binding(0, m_skybox));
            desc.entries.push_back(image_binding(1, m_prefiltered, mip));
            desc.entries.push_back(ubo_binding(2, ubo));
            const gpu::bind_group bg = gpu.create_bind_group(desc);
            groups.push_back(bg);
            prefilter_groups.push_back(bg);
            prefilter_sizes.push_back(std::max(1u, face_size >> mip));
        }

        constexpr uint32_t local = 8;
        const auto groups_for = [](uint32_t extent) { return (extent + local - 1) / local; };

        auto encoder = gpu.create_command_encoder();
        {
            auto pass = encoder->begin_compute_pass();

            pass->set_pipeline(brdf_pipe);
            pass->set_bind_group(0, brdf_bg);
            pass->dispatch(groups_for(brdf_size), groups_for(brdf_size), 1);

            pass->set_pipeline(irr_pipe);
            pass->set_bind_group(0, irr_bg);
            pass->dispatch(groups_for(irradiance_size), groups_for(irradiance_size), 6);

            pass->set_pipeline(pre_pipe);
            for (uint32_t mip = 0; mip < prefilter_mips; ++mip)
            {
                const uint32_t size = prefilter_sizes[mip];
                pass->set_bind_group(0, prefilter_groups[mip]);
                pass->dispatch(groups_for(size), groups_for(size), 6);
            }

            pass->end();
        }
        // The submit returns the storage images to their sampled resting
        // state, which makes the image stores visible to the passes that
        // sample these textures (see gpu/resource_state.hpp).
        gpu.submit(std::move(encoder));

        // The scaffold is single-use; release it now that the tables hold
        // their results. The three output textures persist.
        for (auto g : groups)
        {
            gpu.destroy(g);
        }
        for (auto b : buffers)
        {
            gpu.destroy(b);
        }
        for (auto p : pipelines)
        {
            gpu.destroy(p);
        }
        for (auto l : layouts)
        {
            gpu.destroy(l);
        }
        for (auto s : shaders)
        {
            gpu.destroy(s);
        }

        LOG_INF("Built IBL environment on GPU (skybox %ux%u, prefilter mips %u, irradiance %u, brdf %u)",
                face_size,
                face_size,
                prefilter_mips,
                irradiance_size,
                brdf_size);
    }
} // namespace rendering_engine
