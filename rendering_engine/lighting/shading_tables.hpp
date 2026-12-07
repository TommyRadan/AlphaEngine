// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shading_tables.hpp
 * @brief The lit materials' look-up tables in one texture: the split-sum
 *        environment BRDF table with the sheen's directional albedo, and
 *        the two LTC tables of the rect lights.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    /**
     * @brief The look-up tables every lit material samples, three tiles of
     *        @ref tile_size squared RGBA16F texels side by side in one
     *        texture, bound where the split-sum BRDF table is
     *        (shaders/include/lit_shading.hlsli), so the tables take one
     *        texture entry of a material's group however many there are:
     *
     * - tile 0, the split-sum environment BRDF table (scale, bias) and the
     *   sheen's directional albedo (@ref sheen_albedo) in its third channel,
     *   indexed by (N.V, roughness) at its texel centres, built as the
     *   environment probe builds its own (environment_probe.hpp): on the GPU
     *   where the device prefilters with compute, else on the CPU, so the
     *   image-based lighting is the same as with the probe's table;
     * - tile 1, each LTC cell's inverse transform (ltc_tables.hpp);
     * - tile 2, each LTC cell's magnitudes.
     *
     * The renderer builds it once, whether or not an environment is
     * attached, since the rect lights need it either way.
     */
    class ALPHA_API shading_tables
    {
    public:
        /** @brief The side of each tile, in texels: the BRDF table's and the LTC tables' size. */
        static constexpr uint32_t tile_size = 64;
        /** @brief The tiles side by side. */
        static constexpr uint32_t tile_count = 3;

        /** @brief Builds the tables on @p device. */
        explicit shading_tables(gpu::device& device);
        ~shading_tables();

        shading_tables(const shading_tables&) = delete;
        shading_tables& operator=(const shading_tables&) = delete;

        /** @brief The texture, @ref tile_count tiles wide and one tile high. */
        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

    private:
        void build_brdf_on_gpu();
        void build_brdf_on_cpu();
        void write_ltc_tiles();

        gpu::device* m_device;
        gpu::texture m_texture{};
    };
} // namespace rendering_engine
