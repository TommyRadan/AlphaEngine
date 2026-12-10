// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file screen_probes.hpp
 * @brief Dynamic global illumination's screen probes: where they lie, the
 *        rays they trace and how their light reaches the pixels;
 *        device-free, the CPU twins of @c shaders/passes/screen_probe_trace.hlsl
 *        and @c screen_probe_gather.hlsl.
 *
 * **Placement.** A probe stands on the surface at the centre of each tile of
 * @ref screen_probe_spacing pixels square of the view, at the depth and
 * normal the depth pre-pass left there (@ref screen_probe_grid,
 * @ref screen_probe_pixel); a tile whose centre shows no surface has no
 * probe.
 *
 * **Rays.** Each probe traces @ref screen_probe_rays rays over the sphere,
 * the spherical Fibonacci points (@ref screen_probe_direction) turned by a
 * rotation that changes every frame, so the frames between them cover the
 * sphere densely. A ray's radiance is projected onto the order-one
 * spherical harmonics (@ref screen_probe_sh, 4 coefficients a colour
 * channel), which keep the low frequencies irradiance needs.
 *
 * **Time.** A probe's harmonics are blended into those its tile held the
 * frame before by @ref screen_probe_blend, so the noise of a frame's few
 * rays settles over frames; a camera cut, a resize or a first frame starts
 * over.
 *
 * **Gather.** Each pixel takes the irradiance about its normal
 * (@ref screen_probe_irradiance) of the four probes around it, weighted
 * bilinearly and by how near their depth lies to its own
 * (@ref screen_probe_depth_weight), so light does not leak across depth
 * edges; a pixel no probe near it holds keeps the baked light.
 */

#pragma once

#include <array>
#include <cstdint>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/lighting/global_distance_field.hpp>

namespace rendering_engine
{
    /** @brief The pixels between two probes along each axis. */
    inline constexpr uint32_t screen_probe_spacing = 16;

    /** @brief The rays each probe traces a frame. */
    inline constexpr uint32_t screen_probe_rays = 64;

    /** @brief The share of its history a probe keeps each frame, the rest this frame's rays. */
    inline constexpr float screen_probe_history_weight = 0.9f;

    /** @brief The probes across and down a view of @p width x @p height pixels. */
    struct screen_probe_grid
    {
        uint32_t columns{0};
        uint32_t rows{0};

        static screen_probe_grid of(uint32_t width, uint32_t height) noexcept
        {
            return {(width + screen_probe_spacing - 1) / screen_probe_spacing,
                    (height + screen_probe_spacing - 1) / screen_probe_spacing};
        }

        uint32_t count() const noexcept
        {
            return columns * rows;
        }
    };

    /**
     * @brief The pixel probe (@p column, @p row) stands on in a view of
     *        @p width x @p height pixels: its tile's centre, held inside
     *        the view.
     */
    ALPHA_API std::array<uint32_t, 2>
    screen_probe_pixel(uint32_t column, uint32_t row, uint32_t width, uint32_t height) noexcept;

    /** @brief The @p index-th of @p count spherical Fibonacci directions, unit length. */
    ALPHA_API core::math::vec3 screen_probe_direction(uint32_t index, uint32_t count) noexcept;

    /** @brief Order-one spherical harmonics of one colour channel: L00, L1-1, L10, L11. */
    using screen_probe_sh = std::array<float, 4>;

    /**
     * @brief The four basis functions' values in direction @p d (unit),
     *        in the order of @ref screen_probe_sh.
     */
    ALPHA_API screen_probe_sh screen_probe_basis(const core::math::vec3& d) noexcept;

    /**
     * @brief The irradiance about normal @p n of light whose harmonics are
     *        @p sh (Ramamoorthi and Hanrahan's cosine convolution), at
     *        least 0.
     */
    ALPHA_API float screen_probe_irradiance(const screen_probe_sh& sh, const core::math::vec3& n) noexcept;

    /** @brief The harmonics @p history and this frame's @p current blend into. */
    ALPHA_API screen_probe_sh screen_probe_blend(const screen_probe_sh& history,
                                                 const screen_probe_sh& current,
                                                 bool history_valid) noexcept;

    /**
     * @brief How much a probe at view depth @p probe_depth counts for a
     *        pixel at @p pixel_depth: 1 at the same depth, falling to 0 as
     *        they part by a tenth of the pixel's depth.
     */
    ALPHA_API float screen_probe_depth_weight(float pixel_depth, float probe_depth) noexcept;

    /**
     * @brief A rotation, the same for every probe in a frame and a new one
     *        each frame (@p frame), that the rays' directions are turned by.
     */
    ALPHA_API core::math::mat4 screen_probe_rotation(uint64_t frame) noexcept;

    /**
     * @brief The block the probes are traced and gathered with (the
     *        ProbeParams block of @c shaders/passes/screen_probe_trace.hlsl
     *        and @c screen_probe_gather.hlsl, std140).
     */
    struct gpu_screen_probe_params
    {
        /** @brief The inverse of the view-projection the depth was drawn with. */
        core::math::mat4 inverse_view_projection{};
        core::math::mat4 view{};
        /** @brief The frame's @ref screen_probe_rotation. */
        core::math::mat4 rotation{};
        /** @brief The probes across and down, then the view's pixels across and down. */
        std::array<uint32_t, 4> grid{};
        /**
         * @brief The ambient radiance a ray that hits nothing brings back in
         *        rgb; w 1 where the environment's irradiance adds to it.
         */
        std::array<float, 4> sky{};
        /**
         * @brief x 1 while the probes of the frame before may be read; y the
         *        instance records the trace through the field may read.
         */
        std::array<float, 4> history{};
        /**
         * @brief The global distance field's levels as
         *        @c pack_global_distance_field_params writes them, which
         *        the trace through the field reads.
         */
        std::array<float, 8 * global_distance_field_levels> field{};
    };
    static_assert(sizeof(gpu_screen_probe_params) == 368);

    /**
     * @brief One card of the surface cache as the probes' rays read it (the
     *        CardRecord of @c shaders/include/surface_cache_lookup.hlsli,
     *        std430): its projection from its mesh's object space, its
     *        tile's first texel and its size in texels, and its face.
     */
    struct gpu_surface_card_record
    {
        core::math::mat4 object_to_card{};
        std::array<float, 4> tile{};
        uint32_t face{0};
        std::array<uint32_t, 3> pad{};
    };
    static_assert(sizeof(gpu_surface_card_record) == 96);

    /**
     * @brief One instance of the ray-tracing scene as the probes' rays read
     *        it (InstanceRecord, std430): its world-to-object matrix and the
     *        run of card records of its mesh, 0 cards for an instance the
     *        cache does not hold.
     */
    struct gpu_surface_instance_record
    {
        core::math::mat4 world_to_object{};
        uint32_t first_card{0};
        uint32_t card_count{0};
        std::array<uint32_t, 2> pad{};
    };
    static_assert(sizeof(gpu_surface_instance_record) == 80);
} // namespace rendering_engine
