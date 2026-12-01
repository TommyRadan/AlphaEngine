// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file texture_residency.hpp
 * @brief Which mip levels of each streamed texture should be resident:
 *        the level its on-screen size asks for, cut back to fit a budget.
 *
 * Device-free, so it is unit-tested; the asset cache's texture streamer
 * feeds it every frame and reads, or evicts, levels to match its plan.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace rendering_engine
{
    /** @brief One streamed texture, as the residency plan sees it. */
    struct residency_input
    {
        std::uint32_t width{0};
        std::uint32_t height{0};
        std::uint32_t level_count{1};
        /**
         * @brief The finest level kept resident whatever the demand or the
         *        budget: the floor every texture streams up from.
         */
        std::uint32_t floor_level{0};
        /**
         * @brief The most screen pixels across any draw sampling the texture
         *        covers this frame, 0 when none is in view.
         */
        float demand_pixels{0.0f};
    };

    /**
     * @brief The finest level a texture needs for @p demand_pixels pixels
     *        across: the first level no larger than the demand, so a texel
     *        covers at least a pixel, and never past @p floor_level.
     */
    std::uint32_t wanted_level(const residency_input& texture);

    /** @brief The bytes of an RGBA8 texture's levels from @p first_level to its last. */
    std::uint64_t resident_bytes(const residency_input& texture, std::uint32_t first_level);

    /**
     * @brief The first resident level of each texture in @p textures: its
     *        @ref wanted_level, then, while the textures together hold more
     *        than @p budget_bytes, the texture asking for the fewest screen
     *        pixels gives up its finest level (the larger texture first among
     *        equals), until the plan fits or every texture is at its floor.
     *
     * A texture never goes past its floor, so a budget smaller than the
     * floors alone is exceeded by them.
     */
    std::vector<std::uint32_t> plan_residency(std::span<const residency_input> textures, std::uint64_t budget_bytes);
} // namespace rendering_engine
