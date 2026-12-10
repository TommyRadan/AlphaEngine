// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file volume.hpp
 * @brief Sparse volumes placed in the world: a NanoVDB grid of density,
 *        and optionally of temperature, that the volumetric fog pass
 *        marches beside the height fog.
 *
 * A volume's medium (@ref volume_settings) is its asset's @c density grid
 * times @ref volume_settings::density_scale, an extinction coefficient per
 * world unit; it scatters @ref volume_settings::albedo of what it
 * extinguishes and, where its asset has a @c temperature grid, emits light
 * along a blackbody curve (@ref volume_emission). The proxy places the
 * grid's world space by its owner's world matrix, so a node moves, turns and
 * scales the volume.
 */

#pragma once

#include <memory>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/pool.hpp>

namespace assets
{
    struct volume_asset;
} // namespace assets

namespace rendering_engine
{
    struct volume_proxy_tag;

    /** @brief Names a @ref volume_proxy in the @ref render_world that created it. */
    using volume_proxy_handle = core::pool_handle<volume_proxy_tag>;

    /** @brief What a volume holds and how its medium scatters and glows: everything but its pose. */
    struct volume_settings
    {
        /** @brief The grids, shared by every volume that loaded the same file; none draws nothing. */
        std::shared_ptr<const assets::volume_asset> asset;

        /** @brief The extinction per world unit a density of 1 stands for. */
        float density_scale{1.0f};

        /** @brief The share of the light it extinguishes that the medium scatters, per channel (1: white smoke). */
        core::math::vec3 albedo{1.0f, 1.0f, 1.0f};

        /**
         * @brief The light the medium emits per world unit at 1500 K, in the
         *        units of the scene's lights; 0 (the default) emits nothing.
         */
        float emission_strength{0.0f};

        /** @brief The kelvin a temperature value of 1 stands for: kelvin = value * scale + offset. */
        float temperature_scale{1.0f};

        /** @brief The kelvin a temperature value of 0 stands for. */
        float temperature_offset{0.0f};

        /** @brief Whether the volume is drawn. */
        bool enabled{true};
    };

    /** @brief A volume in the world: its settings, its placement and whether its owner is active. */
    struct volume_proxy
    {
        volume_settings settings{};

        /** @brief The matrix that places the grids' world space in render space (its owner's world matrix). */
        core::math::mat4 world{1.0f};

        /** @brief Whether the volume's owner is active; drawn while this and @ref volume_settings::enabled hold. */
        bool active{true};
    };

    /** @brief Whether @p proxy is drawn: enabled, active and holding a grid named @c density. */
    ALPHA_API bool volume_drawn(const volume_proxy& proxy) noexcept;

    /** @brief The render-space box enclosing the active voxels of @p proxy's density grid; empty when it has none. */
    ALPHA_API core::math::aabb volume_world_bounds(const volume_proxy& proxy) noexcept;

    /**
     * @brief The linear Rec. 709 colour of a blackbody at @p kelvin, of
     *        luminance 1: the Planckian locus's chromaticity (Kim et al.'s
     *        cubic fit, held to 1667 K below and 25000 K above), the CPU twin
     *        of @c blackbody_color in @c shaders/passes/volumetric_fog.hlsl.
     */
    ALPHA_API core::math::vec3 blackbody_color(float kelvin) noexcept;

    /**
     * @brief The light a volume emits per world unit at @p kelvin, for an
     *        @p emission_strength at 1500 K: the blackbody colour scaled by
     *        Stefan-Boltzmann's fourth power of the temperature over 1500 K,
     *        faded in over 200 K from the Draper point (798 K), below which
     *        nothing glows. The CPU twin of @c volume_emission in
     *        @c shaders/passes/volumetric_fog.hlsl.
     */
    ALPHA_API core::math::vec3 volume_emission(float kelvin, float emission_strength) noexcept;
} // namespace rendering_engine
