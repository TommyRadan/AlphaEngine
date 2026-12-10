// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file rasterization_rate.hpp
 * @brief Rasterization rate maps in the RHI: a render pass drawn at a
 *        coarser rate in some columns and rows of the screen, into a
 *        smaller physical target.
 *
 * Metal's way of varying the shading rate. It has no shading rate image
 * (shading_rate.hpp); instead a render pass may carry a rate map that
 * gives each column zone and each row zone of the screen a quality in
 * (0, 1]: 1 draws the zone's pixels one to one, 0.5 at half their count,
 * and so on. The pass draws into attachments of the map's physical size,
 * smaller than the screen, the zones squeezed by their quality, while its
 * viewport, scissor and every position its shaders compute stay in screen
 * coordinates. What reads the result afterwards finds each screen pixel
 * at the physical position the device maps it to, which
 * @c device::map_rasterization_rate gives column by column and row by row
 * (the mapping is separable: a pixel's physical x depends on its screen x
 * alone, and its y on its y).
 *
 * A device reports the feature in @c device_features::rasterization_rate_map:
 * Metal where @c supportsRasterizationRateMap says so; Vulkan, Direct3D
 * 12, WebGPU and the null device do not.
 *
 * Device-free and unit-tested, but for the device's mapping.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief A rasterization rate map: the screen it covers and the
     *        quality of each of its column and row zones, left to right
     *        and top to bottom, each zone an equal share of the screen.
     */
    struct rasterization_rate_map
    {
        uint32_t screen_width{0};
        uint32_t screen_height{0};
        std::vector<float> columns;
        std::vector<float> rows;

        bool operator==(const rasterization_rate_map&) const = default;
    };

    /**
     * @brief Where a rate map puts the screen: the size of the physical
     *        target its pass draws into, and the physical position of the
     *        centre of each screen pixel column and row, in physical
     *        pixels.
     */
    struct rasterization_rate_layout
    {
        uint32_t physical_width{0};
        uint32_t physical_height{0};
        std::vector<float> physical_x;
        std::vector<float> physical_y;
    };

    /** @brief The quality a zone takes to draw one fragment for every @p side pixels along an axis. */
    constexpr float rasterization_rate_quality(uint32_t side) noexcept
    {
        return side == 0 ? 1.0f : 1.0f / static_cast<float>(side);
    }

    /**
     * @brief Whether @p map can be drawn through: a screen of some size,
     *        at least one zone along each axis, and every quality in
     *        (0, 1].
     */
    ALPHA_API bool rasterization_rate_map_valid(const rasterization_rate_map& map) noexcept;

    /**
     * @brief @p qualities, zones along one axis, merged into at most
     *        @p max_count zones of as near equal a share as whole zones
     *        allow, each the finest (highest) quality of the zones it
     *        merges, so no part of the screen draws coarser than asked.
     *        Unchanged when it fits; empty for a @p max_count of 0.
     */
    ALPHA_API std::vector<float> reduce_rasterization_rates(std::span<const float> qualities, size_t max_count);

    /** @brief A hash of everything @p map holds, for a cache of the backend objects made from it. */
    ALPHA_API uint64_t rasterization_rate_map_hash(const rasterization_rate_map& map) noexcept;
} // namespace rendering_engine::gpu
