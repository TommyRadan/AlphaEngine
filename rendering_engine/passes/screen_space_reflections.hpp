// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file screen_space_reflections.hpp
 * @brief The device-free half of the screen-space reflections: the ray a
 *        reflection is traced along in the previous frame's picture, the
 *        hierarchical trace through the nearest-depth pyramid, the blend
 *        weight and blur of a hit, and the parameters block the lit
 *        materials read; mirrored by
 *        @c shaders/include/screen_space_reflection_trace.hlsli.
 *
 * A reflection is traced through the view's previous frame, which the
 * reflection history pass keeps (@ref screen_space_reflection_pass): its
 * HDR scene colour as it left the scene stage, with a mip chain the
 * roughness blurs through, and beside it each texel's view depth, reduced
 * level by level to the nearest depth beneath it. A fragment's reflection,
 * from its world position along the reflected view direction for
 * @ref screen_space_reflection_settings::max_distance, is projected into
 * that frame through its view-projection and clipped to the near plane and
 * the picture (@ref clip_screen_space_ray). Its texture coordinate and NDC
 * depth then run linearly along the picture, so the trace
 * (@ref trace_screen_space_ray) walks it a cell of some pyramid level at
 * a time, each step running from where the ray enters a cell to where it
 * leaves it, so every cell the line crosses is tested, a diagonal's corner
 * cells included: a step whose ray stays nearer than the cell's nearest
 * depth is empty and climbs a level, one that may meet a surface
 * descends, and a step across one texel of the finest level hits it when
 * the ray, somewhere along the step, passes behind the texel's depth by
 * more than the self bias and comes within the thickness of it, so a
 * steep ray that crosses the depth between two samples still hits. The hit's colour is read at the
 * mip the roughness spreads the reflection over at that distance
 * (@ref screen_space_reflection_mip), and blends over the probes' and the
 * environment's specular by a weight that fades at the picture's edges
 * and towards the roughest surfaces traced
 * (@ref screen_space_reflection_confidence).
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/post_settings.hpp>

namespace rendering_engine
{
    /// The texture coordinates, along the picture's edges, over which a
    /// reflection fades out before it leaves the picture.
    inline constexpr float screen_space_reflection_edge_fade = 0.1f;

    /// The share of @ref screen_space_reflection_settings::max_roughness
    /// below it over which a reflection fades out towards rougher surfaces.
    inline constexpr float screen_space_reflection_roughness_fade = 0.25f;

    /// The view depth, relative to the depth met, that a ray must pass
    /// behind it by to hit it, so a surface does not reflect itself; never
    /// more than half the thickness, so a far surface can still be hit.
    inline constexpr float screen_space_reflection_self_bias = 0.002f;

    /**
     * @brief The lens a depth is linearised with: x the projection's
     *        [2][2], y its [3][2], z 1 for a perspective projection and 0
     *        for an orthographic one.
     */
    ALPHA_API core::math::vec4 screen_space_reflection_lens(const core::math::mat4& projection) noexcept;

    /**
     * @brief The positive view depth of NDC depth @p depth through @p lens
     *        (@ref screen_space_reflection_lens); increases with @p depth.
     */
    ALPHA_API float screen_space_view_depth(float depth, const core::math::vec4& lens) noexcept;

    /**
     * @brief The view depths of one picture with, at every level of its
     *        chain, the nearest depth beneath each texel: what the
     *        reflection history keeps in its alpha, on the CPU.
     *
     * Each level halves the one above, rounding down, to 1x1; a texel holds
     * the nearest of the 2x2 texels it covers and, along an odd edge of the
     * level above, the extra row or column too, as the history's reduction
     * kernel does.
     */
    class ALPHA_API nearest_depth_levels
    {
    public:
        /** @brief Builds the chain over @p depths, @p width x @p height view depths, row by row. */
        nearest_depth_levels(std::span<const float> depths, uint32_t width, uint32_t height);

        uint32_t levels() const noexcept
        {
            return static_cast<uint32_t>(m_levels.size());
        }

        uint32_t width(uint32_t level) const noexcept;
        uint32_t height(uint32_t level) const noexcept;

        /** @brief The depth at texel (@p x, @p y) of @p level, clamped to the level. */
        float at(uint32_t level, int x, int y) const noexcept;

    private:
        uint32_t m_width{0};
        uint32_t m_height{0};
        std::vector<std::vector<float>> m_levels;
    };

    /**
     * @brief A reflection in the previous frame's picture: xy its texture
     *        coordinate, z its NDC depth, at both ends.
     */
    struct screen_space_ray
    {
        core::math::vec3 start{0.0f, 0.0f, 0.0f};
        core::math::vec3 end{0.0f, 0.0f, 0.0f};
    };

    /**
     * @brief The part of a reflection from @p clip_start to @p clip_end, in
     *        the previous frame's clip space, that lies past the near plane
     *        and inside the picture, in @p ray; false when its start does
     *        not, or nothing of it does.
     */
    ALPHA_API bool clip_screen_space_ray(const core::math::vec4& clip_start,
                                         const core::math::vec4& clip_end,
                                         screen_space_ray& ray) noexcept;

    /** @brief What @ref trace_screen_space_ray walks with. */
    struct screen_space_trace
    {
        /// The most steps the trace takes.
        uint32_t max_steps{64};

        /// How far behind a depth a ray hits it, in view depth.
        float thickness{0.1f};

        /// The lens the ray's depths are linearised with.
        core::math::vec4 lens{0.0f, 0.0f, 0.0f, 0.0f};
    };

    /** @brief Where a trace met the depth, if it did. */
    struct screen_space_hit
    {
        bool hit{false};

        /// The texture coordinate of the texel hit.
        core::math::vec2 uv{0.0f, 0.0f};

        /// The texels of the finest level from the ray's start to the hit,
        /// along its longer axis.
        float distance{0.0f};
    };

    /**
     * @brief Traces @p ray through @p depths, the nearest-depth chain of the
     *        picture it lies in (see the file's comment), from the edge of
     *        the texel it starts in, and returns where it first passes
     *        behind a texel's depth by more than the self bias while
     *        coming within @p trace's thickness of it.
     */
    ALPHA_API screen_space_hit trace_screen_space_ray(const nearest_depth_levels& depths,
                                                      const screen_space_ray& ray,
                                                      const screen_space_trace& trace) noexcept;

    /**
     * @brief The mip of the reflection history a hit @p distance texels
     *        away is read at for a surface of perceptual @p roughness: the
     *        level whose texels are as wide as the lobe spreads there, in
     *        [0, @p levels - 1].
     */
    ALPHA_API float screen_space_reflection_mip(float roughness, float distance, uint32_t levels) noexcept;

    /**
     * @brief The weight, in [0, 1], a hit at @p uv blends over the probes'
     *        specular with for a surface of perceptual @p roughness: faded
     *        over @ref screen_space_reflection_edge_fade at the picture's
     *        edges and to 0 at @p max_roughness.
     */
    ALPHA_API float
    screen_space_reflection_confidence(const core::math::vec2& uv, float roughness, float max_roughness) noexcept;

    /**
     * @brief The traces' settings the lit materials read, three vec4 the
     *        per-frame block carries (@ref view_globals), mirrored by
     *        @c ScreenSpaceReflectionParams in
     *        @c shaders/include/screen_space_reflection_trace.hlsli.
     */
    struct gpu_screen_space_reflection_params
    {
        // x the maximum distance, y the thickness, z the maximum
        // roughness, w the maximum steps.
        core::math::vec4 trace{0.0f, 0.0f, 0.0f, 0.0f};
        // x 1 when the history holds the view's previous frame (else the
        // materials trace nothing), y its levels, zw its size in texels.
        core::math::vec4 history{0.0f, 0.0f, 0.0f, 0.0f};
        // The lens the history's depths were linearised with
        // (@ref screen_space_reflection_lens).
        core::math::vec4 lens{0.0f, 0.0f, 0.0f, 0.0f};
    };
    static_assert(sizeof(gpu_screen_space_reflection_params) == 48,
                  "gpu_screen_space_reflection_params mirrors ScreenSpaceReflectionParams");

    /**
     * @brief The block for @p settings over a history of @p levels levels
     *        of @p width x @p height texels, written through @p lens, which
     *        holds the view's previous frame when @p valid.
     */
    ALPHA_API gpu_screen_space_reflection_params
    pack_screen_space_reflection_params(const screen_space_reflection_settings& settings,
                                        bool valid,
                                        uint32_t levels,
                                        uint32_t width,
                                        uint32_t height,
                                        const core::math::vec4& lens) noexcept;
} // namespace rendering_engine
