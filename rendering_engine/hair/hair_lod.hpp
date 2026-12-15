// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_lod.hpp
 * @brief The level a hair draws at: its render strands near, cards over its
 *        guides far, switched by screen size through @ref select_lod.
 *
 * The two levels are a mesh's levels of detail to @ref select_lod: the
 * strands with no error, the cards with the error they draw the strands
 * with, the spacing its cards are drawn at (@ref hair_card_spacing) unless
 * the hair names another
 * (@ref hair_appearance::card_error), so a hair turns to cards once that
 * spacing covers fewer pixels than @ref graphics_settings::lod_error_pixels,
 * and back with the hysteresis a mesh's levels have.
 */

#pragma once

#include <cstdint>

#include <assets/strands.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <rendering_engine/mesh_lod.hpp>

namespace rendering_engine
{
    struct hair_proxy;

    /** @brief A hair's levels of detail. */
    enum class hair_level : std::uint32_t
    {
        /** @brief The render strands, as ribbons a strand wide. */
        strands = 0,
        /** @brief Cards over the guides, as ribbons a share of the guides' spacing wide (hair_renderer.hpp). */
        cards = 1,
    };

    /**
     * @brief The mean distance from each guide's root to the nearest other guide's root, in the strands' space;
     *        0 for fewer than two guides.
     */
    ALPHA_API float hair_guide_spacing(const assets::strand_asset& strands);

    /**
     * @brief The box in render space that holds every point @p proxy's strands can reach: its guides' roots
     *        placed by their frames, grown by its longest guide's length. Empty (min above max) with no guide.
     */
    ALPHA_API core::math::aabb hair_bounds(const hair_proxy& proxy);

    /**
     * @brief The level a hair of @p bounds (render space) draws at for @p view, its cards drawing the strands
     *        with @p card_error (render units) of error; @p current is the level it drew at last.
     */
    ALPHA_API hair_level select_hair_level(const core::math::aabb& bounds,
                                           float card_error,
                                           const lod_view& view,
                                           hair_level current);
} // namespace rendering_engine
