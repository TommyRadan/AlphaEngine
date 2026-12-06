// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lightmap_baker.hpp
 * @brief The lightmap bake's GPU path tracer: the light reaching each
 *        texel of a bake (assets/lightmap_bake.hpp), traced through the
 *        scene's static triangles in compute (shaders/passes/lightmap_bake.hlsl).
 *
 * The baker uploads the triangles in the order of their bounding volume
 * hierarchy (assets/bvh.hpp), the hierarchy, the texels and the lights,
 * then traces a run of paths per texel in each of a number of passes, each
 * submitted and waited for on its own, each pass a run of texels at a time
 * (a fixed number per dispatch), so a long bake neither stalls the GPU in
 * one submission nor blocks a caller that wants its progress and a way to
 * stop it. A last dispatch writes each texel's average into a texture the
 * baker reads back. It runs on every backend through compute; a device
 * without compute cannot bake.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/lightmap_bake.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /** @brief One static triangle of a bake, with its diffuse colour and emission. */
    struct lightmap_bake_triangle
    {
        core::math::vec3 a{};
        core::math::vec3 b{};
        core::math::vec3 c{};
        /** @brief The share of light the surface reflects, per channel, from 0 to 1. */
        core::math::vec3 albedo{0.8f, 0.8f, 0.8f};
        /** @brief The radiance the surface emits. */
        core::math::vec3 emissive{0.0f, 0.0f, 0.0f};
    };

    /** @brief What @ref lightmap_baker::trace measures at each texel. */
    enum class lightmap_trace_quantity : uint8_t
    {
        /** @brief The light arriving over the texel's hemisphere, cosine-weighted: irradiance over pi. */
        irradiance,
        /**
         * @brief How far the surfaces around the texel's point lie in a lobe
         *        about its normal: the mean distance and the mean squared
         *        distance, no further than @ref lightmap_trace_options::reach
         *        (an irradiance probe's visibility, assets/irradiance_volume.hpp).
         */
        distance,
    };

    /** @brief How @ref lightmap_baker::trace traces. */
    struct lightmap_trace_options
    {
        /** @brief What each texel's paths measure. */
        lightmap_trace_quantity quantity{lightmap_trace_quantity::irradiance};
        /** @brief Paths traced per texel in all. */
        uint32_t samples{256};
        /** @brief Paths traced per texel in each pass, at most 64. */
        uint32_t samples_per_pass{16};
        /** @brief The surfaces a path may bounce off after the first it meets. */
        uint32_t bounces{2};
        /** @brief The seed of every path's random numbers: the same seed traces the same light. */
        uint32_t seed{1};
        /** @brief How far off a surface a ray starts, in world units, so it does not meet the surface it leaves. */
        float ray_bias{0.002f};
        /** @brief The radiance of the sky, which a path that meets nothing ends in, where @ref sky_cube is not set. */
        core::math::vec3 sky{0.0f, 0.0f, 0.0f};
        /**
         * @brief A cube of the sky's radiance (an environment probe's skybox),
         *        sampled in the direction of a path that meets nothing, in
         *        place of @ref sky; invalid for none.
         */
        gpu::texture sky_cube{};
        /** @brief With @ref lightmap_trace_quantity::distance, the furthest distance a ray measures. */
        float reach{1.0f};
        /**
         * @brief With @ref lightmap_trace_quantity::distance, the power of the
         *        cosine its rays are spread by about the normal: the higher, the
         *        narrower the lobe.
         */
        float lobe_power{50.0f};
    };

    /**
     * @brief Reports a bake's progress, from 0 to 1, between passes; returns
     *        false to stop the bake.
     */
    using lightmap_bake_progress = std::function<bool(float fraction)>;

    class lightmap_baker;

    /**
     * @brief A trace begun with @ref lightmap_baker::begin_trace, run a
     *        dispatch at a time: each @ref step submits the paths of one run of
     *        texels in one pass and waits for them, so a caller that renders
     *        frames (an editor) advances a long bake between them, shows its
     *        progress and drops it to stop. It holds the trace's buffers until
     *        it goes, and needs its baker and device to outlive it.
     */
    class ALPHA_API lightmap_trace
    {
    public:
        ~lightmap_trace();
        lightmap_trace(const lightmap_trace&) = delete;
        lightmap_trace& operator=(const lightmap_trace&) = delete;

        /**
         * @brief Submits the next dispatch and waits for it; nothing once
         *        @ref done. False, with the reason in @p error, when its light
         *        cannot be read back. Runs outside a frame.
         */
        bool step(std::string& error);

        /** @brief Whether every pass has run. */
        bool done() const noexcept;

        /** @brief How far the trace has come, from 0 to 1. */
        float fraction() const noexcept;

        /**
         * @brief The trace's result once @ref done, as @ref lightmap_baker::trace
         *        gives it, or @c std::nullopt with the reason in @p error.
         */
        std::optional<std::vector<core::math::vec3>> finish(std::string& error);

    private:
        friend class lightmap_baker;
        struct state;
        explicit lightmap_trace(std::unique_ptr<state> state);
        std::unique_ptr<state> m_state;
    };

    /** @brief Traces the light of a bake's texels on a device. */
    class ALPHA_API lightmap_baker
    {
    public:
        explicit lightmap_baker(gpu::device& device);
        ~lightmap_baker();

        lightmap_baker(const lightmap_baker&) = delete;
        lightmap_baker& operator=(const lightmap_baker&) = delete;

        /**
         * @brief The light arriving at each of @p texels (irradiance over pi,
         *        one per texel, in order) through @p triangles, lit by
         *        @p lights (ambient ones ignored: the sky stands for them), or
         *        with @ref lightmap_trace_quantity::distance each one's mean
         *        and mean squared distance to them (x and y, z 0), or
         *        @c std::nullopt with the reason in @p error when the device
         *        cannot bake or @p progress stopped it. Runs outside a frame.
         */
        std::optional<std::vector<core::math::vec3>> trace(std::span<const lightmap_bake_triangle> triangles,
                                                           std::span<const light_proxy> lights,
                                                           std::span<const assets::lightmap_texel> texels,
                                                           const lightmap_trace_options& options,
                                                           const lightmap_bake_progress& progress,
                                                           std::string& error);

        /**
         * @brief Begins the trace @ref trace runs, for the caller to advance a
         *        dispatch at a time (@ref lightmap_trace); the same texels,
         *        options and seed give the same light either way. Null, with
         *        the reason in @p error, when the device cannot bake. Runs
         *        outside a frame.
         */
        std::unique_ptr<lightmap_trace> begin_trace(std::span<const lightmap_bake_triangle> triangles,
                                                    std::span<const light_proxy> lights,
                                                    std::span<const assets::lightmap_texel> texels,
                                                    const lightmap_trace_options& options,
                                                    std::string& error);

    private:
        bool ensure_pipelines(std::string& error);
        void release();

        gpu::device* m_device;
        gpu::shader_module m_trace_shader{};
        gpu::shader_module m_resolve_shader{};
        gpu::shader_module m_distance_shader{};
        gpu::bind_group_layout m_trace_layout{};
        gpu::bind_group_layout m_resolve_layout{};
        gpu::pipeline m_trace_pipeline{};
        gpu::pipeline m_resolve_pipeline{};
        gpu::pipeline m_distance_pipeline{};
        gpu::texture m_no_sky{};
    };
} // namespace rendering_engine
