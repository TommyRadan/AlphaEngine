// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file environment_probe.hpp
 * @brief The reflection-probe payload: the image-based-lighting set built
 *        from a cube-map skybox.
 */

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <assets/image.hpp>
#include <core/export.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    /**
     * @brief The unit direction a cube-map texel faces, given its face in
     *        @c gpu::cube_face order (+X, -X, +Y, -Y, +Z, -Z) and its
     *        face-local @p u, @p v in [0, 1]: the Vulkan cube-map convention
     *        @ref environment_probe samples with.
     */
    ALPHA_API core::math::vec3 cube_face_direction(int face, float u, float v);

    /**
     * @brief The split-sum environment BRDF's scale and bias at @p n_dot_v
     *        and @p roughness, integrated on the CPU as the probe's table is
     *        where the device does not prefilter with compute.
     */
    ALPHA_API core::math::vec2 environment_brdf(float n_dot_v, float roughness);

    /**
     * @brief The smallest perceptual sheen roughness the lit shading draws
     *        and @ref sheen_albedo integrates (shaders/include/sheen.hlsli).
     */
    inline constexpr float sheen_min_roughness = 0.07f;

    /**
     * @brief The directional albedo of the sheen lobe of
     *        KHR_materials_sheen (the Charlie distribution with Neubelt's
     *        visibility) at @p n_dot_v and the perceptual @p sheen_roughness,
     *        clamped to @ref sheen_min_roughness: what a white sheen
     *        reflects of a uniform, unit environment, at most 1 (Neubelt's
     *        visibility does not conserve energy at grazing angles, where a
     *        smooth sheen's integral rises past 1). Integrated on the CPU
     *        as the shading tables' kernel (shaders/passes/ibl_brdf_lut.hlsl)
     *        integrates it, for their CPU path.
     */
    ALPHA_API float sheen_albedo(float n_dot_v, float sheen_roughness);

    // The pre-integrated image-based-lighting set derived from a single
    // cube-map background — the payload of the scene's environment
    // (reflection) probe — fed into a standard material as its
    // environment.
    //
    // Constructing an @ref environment_probe uploads the source cube map (HDR,
    // with a mip chain) and derives:
    //  - the @ref skybox cube, which the @ref skybox_pass samples as the
    //    background;
    //  - the @ref prefiltered specular cube, GGX-convolved per roughness
    //    (one roughness per mip level);
    //  - the @ref irradiance cube, a cosine-convolved diffuse table;
    //  - the @ref brdf_lut, the split-sum environment BRDF integration
    //    (a 2D scale/bias table independent of the environment).
    //
    // When the device reports @c device_features::compute_prefilter the three
    // derived tables are convolved on the GPU through compute shaders;
    // otherwise they are built on the CPU and the prefiltered specular
    // falls back to the source cube's box-filtered mip chain.
    //
    // All three are owned by the object, built on the device it is
    // constructed with (which must outlive it) and released in the
    // destructor, so an @ref environment_probe must outlive every pass and
    // material that binds its textures. Build it once (the convolutions are not cheap) and keep
    // it alive for the scene's lifetime.
    struct ALPHA_API environment_probe
    {
        // Build from six HDR cube faces in @c gpu::cube_face order
        // (+X, -X, +Y, -Y, +Z, -Z). Each face is @p face_size *
        // @p face_size RGBA texels laid out row-major, four floats per
        // texel; the alpha channel is ignored. Linear (scene-referred)
        // radiance is expected — no sRGB decode is applied.
        environment_probe(gpu::device& device, uint32_t face_size, const std::array<std::vector<float>, 6>& faces);

        // Build from six LDR face images in the same order. Each image's
        // sRGB texels are decoded to linear radiance before convolution,
        // so ordinary 8-bit skybox PNGs drop straight in.
        environment_probe(gpu::device& device, const std::array<assets::image, 6>& faces);

        ~environment_probe();

        environment_probe(const environment_probe&) = delete;
        environment_probe& operator=(const environment_probe&) = delete;

        // The source skybox cube map: HDR rgba16f with a full mip chain,
        // sampled by the skybox pass for the background.
        gpu::texture skybox() const
        {
            return m_skybox;
        }

        // The prefiltered specular cube map sampled by lit materials at
        // @c roughness * maxMip. On the GPU path this is a dedicated cube
        // whose every mip is GGX-convolved for its roughness; on the CPU
        // fallback it is the source cube's box-filtered mip chain.
        gpu::texture prefiltered() const
        {
            // The GPU path builds a dedicated GGX-convolved cube; the CPU
            // fallback reuses the source mip chain as the specular source.
            return m_prefiltered.valid() ? m_prefiltered : m_skybox;
        }

        // The diffuse irradiance cube map: the source convolved against a
        // cosine-weighted hemisphere, sampled by the surface normal.
        gpu::texture irradiance() const
        {
            return m_irradiance;
        }

        // The environment BRDF look-up table: a 2D rg table indexed by
        // (N·V, roughness) carrying the Fresnel scale and bias of the
        // split-sum approximation.
        gpu::texture brdf_lut() const
        {
            return m_brdf_lut;
        }

    private:
        // Upload the source cube + mip chain, then derive the tables on
        // the GPU or the CPU depending on backend support.
        void build(uint32_t face_size, const std::array<std::vector<float>, 6>& faces);

        // Allocate @ref m_skybox and upload the six source faces + mips.
        void upload_source(uint32_t face_size, const std::array<std::vector<float>, 6>& faces);

        // GPU compute path: dispatch the irradiance, prefilter and BRDF
        // convolutions into freshly allocated storage textures.
        void build_derived_gpu(uint32_t face_size);

        // CPU fallback path: convolve the irradiance cube and integrate
        // the BRDF LUT on the host; prefiltered specular reuses the source
        // mip chain (see @ref prefiltered).
        void build_derived_cpu(uint32_t face_size, const std::array<std::vector<float>, 6>& faces);

        // The device the four textures are created on and released through.
        gpu::device* m_device{nullptr};

        gpu::texture m_skybox{};
        gpu::texture m_prefiltered{};
        gpu::texture m_irradiance{};
        gpu::texture m_brdf_lut{};
    };
} // namespace rendering_engine
