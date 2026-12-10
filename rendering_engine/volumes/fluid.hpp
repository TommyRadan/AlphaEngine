// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fluid.hpp
 * @brief A grid fluid placed in the world: its simulation
 *        (@c fluid_simulation.hpp), how its smoke looks, and the steps its
 *        owner asks the renderer to run each frame.
 */

#pragma once

#include <cstdint>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/pool.hpp>
#include <rendering_engine/volumes/fluid_simulation.hpp>

namespace rendering_engine
{
    struct fluid_proxy_tag;

    /** @brief Names a @ref fluid_proxy in the @ref render_world that created it. */
    using fluid_proxy_handle = core::pool_handle<fluid_proxy_tag>;

    /** @brief How a fluid's smoke looks when the volumetric fog pass marches it. */
    struct fluid_look
    {
        /** @brief The extinction per world unit a density of 1 stands for. */
        float density_scale{4.0f};
        /** @brief The share of the light it extinguishes that the smoke scatters, per channel. */
        core::math::vec3 albedo{0.8f, 0.8f, 0.8f};
        /** @brief The light emitted per world unit at 1500 K (rendering_engine::volume_emission); 0 emits nothing. */
        float emission_strength{0.0f};
    };

    /** @brief A grid fluid in the world. */
    struct fluid_proxy
    {
        fluid_settings simulation{};
        fluid_look look{};

        /** @brief The matrix that places the grid's box in render space (its owner's world matrix). */
        core::math::mat4 world{1.0f};

        /** @brief The steps of @ref fluid_settings::time_step the renderer runs this frame; its owner sets it each
         * frame. */
        std::uint32_t steps{0};

        /** @brief A change of it clears the grid to rest before the next step. */
        std::uint64_t reset_serial{0};

        /** @brief Unique among the world's fluids, set as the proxy is created. */
        std::uint64_t id{0};

        /** @brief Whether the fluid is drawn and simulated: its owner active and it enabled. */
        bool active{true};
        bool enabled{true};
    };
} // namespace rendering_engine
