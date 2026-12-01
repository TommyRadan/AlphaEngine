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
     * own layer of one depth-array texture. The omni pass takes its face size from @ref resolution and every
     * shadow pass its rasterizer slope bias from @ref slope_bias.
     *
     * Shadow-casting spot lights render into square tiles of one depth atlas of @ref atlas_size texels a
     * side: each view gives its @ref max_shadowed_spot_lights most relevant ones a tile, the first of edge
     * @ref spot_tile_size, the next two half of it, the four after them a quarter and so on, never below
     * @ref min_tile_size; a light that finds no room at its edge takes a smaller tile, and one that fits
     * nowhere, or is past the count, is lit unshadowed.
     */
    struct shadow_settings
    {
        /** @brief Upper bound of @ref cascade_count; the lit shaders' shadow block holds this many matrices. */
        static constexpr unsigned int max_cascade_count = 4;

        /** @brief Upper bound of @ref pcf_kernel. */
        static constexpr unsigned int max_pcf_kernel = 8;

        /** @brief Upper bound of @ref max_shadowed_spot_lights. */
        static constexpr unsigned int max_spot_shadow_count = 8;

        /**
         * @brief Edge length, in texels, of each directional cascade's square depth map; each omni cube face
         *        gets half of it. Clamped to the device's texture-size limit.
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

        /** @brief Spot lights a view shadows at most, 0 to @ref max_spot_shadow_count. */
        unsigned int max_shadowed_spot_lights{4};
    };
} // namespace rendering_engine
