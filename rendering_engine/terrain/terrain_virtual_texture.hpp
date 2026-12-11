// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_virtual_texture.hpp
 * @brief A terrain's layers composited into the pages of a virtual texture
 *        spread once across it: the albedo the terrain material blends per
 *        pixel, baked a page at a time at a texel density of the caller's,
 *        unique at every point of the terrain.
 *
 * Device-free: @ref composite_terrain_page writes one page on the CPU,
 * which the virtual texture system runs as a generator on the job pool
 * (resources/virtual_texture.hpp), from a @ref terrain_composite_source the
 * caller builds once and never changes afterwards, so several pages are
 * composited at once. Each texel is the layers' albedos, sampled at the
 * mip of each layer's chain its footprint covers, tinted by their colours
 * and blended by the splat map's weights, in linear light, stored sRGB;
 * a hole's texel (four zero weights) blends the four alike.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <assets/image.hpp>
#include <assets/virtual_texture.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/terrain/terrain_material.hpp>

namespace rendering_engine
{
    /** @brief The most texels across a terrain's virtual albedo. */
    inline constexpr std::uint32_t max_terrain_virtual_texels = 262144;

    /** @brief What a terrain's pages are composited from, built once by @ref make_terrain_composite_source. */
    struct terrain_composite_source
    {
        /** @brief The splat map, a layer's weight per channel. */
        assets::image splat;
        /** @brief Each layer's albedo with its mip chain (sRGB), empty for a layer drawn in its tint alone. */
        std::array<std::vector<assets::image>, terrain_layer_count> layers;
        /** @brief Each layer's tint, linear RGB. */
        std::array<core::math::vec4, terrain_layer_count> colors{};
        /** @brief The metres across one repeat of each layer's albedo. */
        core::math::vec4 scale{8.0f, 8.0f, 8.0f, 8.0f};
        /** @brief The terrain's side in metres. */
        float size{1.0f};
        /**
         * @brief Where the terrain's -X, +Y corner lies, in metres, in the
         *        space the layers tile across: a tile's place in the terrain
         *        it was cut from (assets/terrain_tiles.hpp), so its layers
         *        meet its neighbours'; zero for a terrain that is no tile.
         */
        core::math::vec2 origin{};
    };

    /**
     * @brief A composite source of @p splat and the layers' albedos
     *        @p layers (empty images for none), building each one's mip
     *        chain, the layers tiling from @p origin
     *        (@ref terrain_composite_source::origin); shared, so the
     *        generator and its copies hold it.
     */
    ALPHA_API std::shared_ptr<const terrain_composite_source>
    make_terrain_composite_source(const assets::image& splat,
                                  const std::array<assets::image, terrain_layer_count>& layers,
                                  const std::array<core::math::vec4, terrain_layer_count>& colors,
                                  const core::math::vec4& scale,
                                  float size,
                                  core::math::vec2 origin = {});

    /**
     * @brief The layout of a terrain's virtual albedo: a square of about
     *        @p texels_per_metre texels per metre across a terrain
     *        @p size metres across, rounded up to whole pages of
     *        @p page_size texels a power of two across, so the image fills
     *        the virtual extent; @c std::nullopt for a size or density of
     *        0 or more than @ref max_terrain_virtual_texels texels across.
     */
    ALPHA_API std::optional<assets::virtual_texture_layout>
    terrain_virtual_layout(float size, float texels_per_metre, std::uint32_t page_size, std::uint32_t border);

    /**
     * @brief Writes @p page of @p layout, with its border, composited from
     *        @p source, into @p out (@c layout.page_bytes() bytes); false
     *        when @p out is too small or the page is not the layout's.
     */
    ALPHA_API bool composite_terrain_page(const terrain_composite_source& source,
                                          const assets::virtual_texture_layout& layout,
                                          const assets::virtual_page& page,
                                          std::span<std::byte> out);
} // namespace rendering_engine
