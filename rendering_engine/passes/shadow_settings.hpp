// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shadow_settings.hpp
 * @brief Shadow-map configuration, read once during rendering-engine init.
 */

#pragma once

namespace rendering_engine
{
    /**
     * @brief Shadow-map configuration, read once during rendering-engine init.
     *
     * The directional light casts through cascaded shadow maps: the camera's view depth, from its near plane out
     * to @ref distance, is split into @ref cascade_count slices (a log / uniform blend), each rendered into its
     * own layer of one depth-array texture. Every shadow pass takes its rasterizer slope bias from
     * @ref slope_bias.
     *
     * Shadow-casting point and spot lights render into square tiles of one depth atlas of @ref atlas_size
     * texels a side: each view gives its @ref max_shadowed_spot_lights most relevant spot lights a tile and
     * its @ref max_shadowed_point_lights most relevant point lights six, one per cube face, and its
     * @ref max_shadowed_area_lights most relevant area lights five or six. The first light of
     * each kind gets tiles of edge @ref spot_tile_size or @ref point_tile_size, the next two half of it, the
     * four after them a quarter and so on, never below @ref min_tile_size; a light that finds no room at its
     * edge takes smaller tiles, and one that fits nowhere, or is past the count, is lit unshadowed. A tile
     * whose light and casters did not change since the frame before is not rendered again while
     * @ref cache_static_tiles is set.
     *
     * With @ref virtual_shadow_maps set the directional light casts through a virtual shadow map in place of
     * the cascades (@c virtual_shadow_pass, @c virtual_shadow_map.hpp): @ref virtual_levels camera-centred
     * clipmap levels of 128-texel pages, level 0 @ref virtual_first_extent world units across and each level
     * after twice the one before, so a receiver's texels keep about the same size on screen near and far. Only
     * the pages a visible receiver needs take a slot of the physical pool, one depth texture of
     * @ref virtual_pool_size texels a side, rendered at most @ref virtual_page_budget a frame, the coarsest
     * first; a page keeps its depth until a caster reaching it changes or the light turns. The budget of
     * memory is the pool alone: 4096 texels a side, 64 MiB of 32-bit depth, holds 1024 pages. The shadowed
     * spot and point lights (@ref max_shadowed_spot_lights, @ref max_shadowed_point_lights) then cast through
     * the same pool as well, a spot light's view and a point light's six cube faces each a pyramid of mips of
     * pages, 2048 texels a side at the finest, the mip a receiver reads following its distance from the
     * camera; the atlas keeps the area lights.
     */
    struct shadow_settings
    {
        /** @brief Upper bound of @ref cascade_count; the lit shaders' shadow block holds this many matrices. */
        static constexpr unsigned int max_cascade_count = 4;

        /** @brief Upper bound of @ref pcf_kernel. */
        static constexpr unsigned int max_pcf_kernel = 8;

        /** @brief Upper bound of @ref virtual_levels. */
        static constexpr unsigned int max_virtual_levels = 16;

        /** @brief Upper bound of @ref max_shadowed_spot_lights. */
        static constexpr unsigned int max_spot_shadow_count = 8;

        /** @brief Upper bound of @ref max_shadowed_point_lights. */
        static constexpr unsigned int max_point_shadow_count = 4;

        /** @brief Upper bound of @ref max_shadowed_area_lights. */
        static constexpr unsigned int max_area_shadow_count = 2;

        /**
         * @brief Edge length, in texels, of each directional cascade's square depth map. Clamped to the
         *        device's texture-size limit.
         */
        unsigned int resolution{2048};

        /** @brief View depth, in world units, the directional cascades cover in front of the camera. */
        float distance{25.0f};

        /** @brief Number of directional cascades, 1 to @ref max_cascade_count. */
        unsigned int cascade_count{max_cascade_count};

        /**
         * @brief Receiver-side depth-comparison bias of the directional shadow, as a fraction of a cascade's
         *        reference light-box depth, so it grows with each cascade's size; the lit shader scales it up on
         *        surfaces that turn away from the light.
         */
        float bias{0.0015f};

        /** @brief Slope factor of the rasterizer depth bias every shadow pass renders its casters with. */
        float slope_bias{1.5f};

        /**
         * @brief Hardware-filtered PCF taps per side of the directional shadow kernel: 1 is a single bilinear
         *        comparison over 2x2 texels, and n taps one texel apart span (n + 1) x (n + 1) texels.
         */
        unsigned int pcf_kernel{4};

        /**
         * @brief Edge length, in texels, of the local-light shadow atlas, rounded down to a power of two and
         *        clamped to the device's texture-size limit.
         */
        unsigned int atlas_size{4096};

        /** @brief Edge length, in texels, of the most relevant shadowed spot light's atlas tile. */
        unsigned int spot_tile_size{2048};

        /** @brief The smallest atlas tile a shadowed light is given before it loses its shadow. */
        unsigned int min_tile_size{128};

        /** @brief Edge length, in texels, of each cube-face tile of the most relevant shadowed point light. */
        unsigned int point_tile_size{1024};

        /** @brief Spot lights a view shadows at most, 0 to @ref max_spot_shadow_count. */
        unsigned int max_shadowed_spot_lights{4};

        /** @brief Point lights a view shadows at most, 0 to @ref max_point_shadow_count. */
        unsigned int max_shadowed_point_lights{4};

        /**
         * @brief Area lights (rect, disc, tube) a view shadows at most, 0 to @ref max_area_shadow_count. Each
         *        renders from its centre as a point light does: a one-sided rect or disc into the five cube faces
         *        of its front hemisphere, in its own frame, a two-sided one into all six, and a tube into a point
         *        light's six; their tiles take @ref point_tile_size, halving with the light's rank among the
         *        shadowed area lights.
         */
        unsigned int max_shadowed_area_lights{max_area_shadow_count};

        /**
         * @brief Whether an area light's shadow widens its filter with the light's size, by the distance from
         *        the receiver to the occluders it finds (a penumbra that grows with both); otherwise it filters
         *        with a point light's fixed kernel.
         */
        bool area_penumbra{true};

        /**
         * @brief Whether an atlas tile whose light and casters stayed as they were keeps the depth it holds
         *        instead of being rendered again (see @c shadow_tile_cache).
         */
        bool cache_static_tiles{true};

        /**
         * @brief Whether the directional light casts through the virtual shadow map instead of the cascades.
         */
        bool virtual_shadow_maps{false};

        /** @brief Clipmap levels of the virtual shadow map, 1 to @ref max_virtual_levels. */
        unsigned int virtual_levels{8};

        /**
         * @brief World edge of the virtual shadow map's first level; level n spans 2^n times it, and the last
         *        level's reach, about 0.4 of its edge, is the distance the sun's shadow covers.
         */
        float virtual_first_extent{8.0f};

        /** @brief Light-space depth, in world units, every virtual page's box spans around the camera. */
        float virtual_depth_range{500.0f};

        /**
         * @brief Edge length, in texels, of the virtual shadow map's physical pool, rounded down to a multiple
         *        of the 128-texel page and clamped to the device's texture-size limit.
         */
        unsigned int virtual_pool_size{4096};

        /** @brief Virtual pages rendered at most per frame; the rest wait for the frames after. */
        unsigned int virtual_page_budget{256};

        /**
         * @brief Receiver-side depth bias of the virtual shadow map, in texels of the level read; the lit
         *        shader scales it up on surfaces that turn away from the light.
         */
        float virtual_bias{1.5f};
    };
} // namespace rendering_engine
