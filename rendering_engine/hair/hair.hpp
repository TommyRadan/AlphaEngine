// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair.hpp
 * @brief Strand hair placed in the world: its strands, how they move, the
 *        frames of its guides' roots and the steps its owner asks the
 *        renderer to run each frame.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <assets/strands.hpp>
#include <core/math/mat4.hpp>
#include <core/pool.hpp>
#include <rendering_engine/hair/hair_simulation.hpp>

namespace rendering_engine
{
    struct hair_proxy_tag;

    /** @brief Names a @ref hair_proxy in the @ref render_world that created it. */
    using hair_proxy_handle = core::pool_handle<hair_proxy_tag>;

    /** @brief Strand hair in the world. */
    struct hair_proxy
    {
        /** @brief The render strands and their guides, in the space of the mesh they grow from. */
        std::shared_ptr<const assets::strand_asset> strands;

        /** @brief How the guides move; its capsules in render space. */
        hair_simulation_settings simulation{};

        /** @brief One per guide: its root's frame, from the strands' space into render space (hair_simulation.hpp). */
        std::vector<core::math::mat4> frames;

        /** @brief The steps of @ref hair_simulation_settings::time_step the renderer runs this frame; its owner sets it
         * each frame. */
        std::uint32_t steps{0};

        /** @brief A change of it puts the guides back at rest before the next step; its owner's. */
        std::uint64_t reset_serial{0};

        /** @brief A change of it puts the guides back at rest too; the render world's, moved with the render origin.
         */
        std::uint64_t origin_serial{0};

        /** @brief Unique among the world's hair, set as the proxy is created. */
        std::uint64_t id{0};

        /** @brief Whether the hair is simulated and drawn: its owner active and it enabled. */
        bool active{true};
        bool enabled{true};
    };
} // namespace rendering_engine
