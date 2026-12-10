// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_cache_lighting.hpp
 * @brief Which of the surface cache's cards are lit again this frame;
 *        device-free.
 *
 * The surface cache (lighting/surface_cache.hpp) keeps, beside each card's
 * capture, the light leaving the card's surface: its radiance. Lighting a
 * card costs a draw over its tile, so only a budget of cards is lit a
 * frame, and the rest keep the light they were last given. The schedule
 * picks them in three tiers:
 *
 * 1. the cards never lit since they were captured, which hold no light;
 * 2. the cards of an instance that changed this frame (it moved, or was
 *    captured again), whose light is wrong where it stands;
 * 3. the cards lit longest ago, so a light that moves or turns reaches
 *    every card in turn.
 *
 * Within a tier the nearest instance's cards come first, then by key and
 * card, so the same frame lists the same cards. With nothing changing, a
 * cache of @c n cards is lit whole every @c ceil(n / budget) frames.
 */

#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine
{
    /** @brief An instance of the cache as the schedule sees it this frame. */
    struct surface_cache_lighting_instance
    {
        uint64_t key{0};
        /** @brief Its cards captured so far; only those are lit. */
        uint32_t captured{0};
        /** @brief How far it lies from the camera. */
        float distance{0.0f};
        /** @brief Whether it moved or was captured again since the last frame. */
        bool changed{false};
    };

    /** @brief A card to light this frame. */
    struct surface_cache_lit_card
    {
        uint64_t key{0};
        uint32_t card{0};

        bool operator==(const surface_cache_lit_card&) const = default;
    };

    /** @brief See the file comment. */
    class ALPHA_API surface_cache_lighting_schedule
    {
    public:
        /** @brief Forgets every card and lights at most @p budget cards a frame. */
        void configure(uint32_t budget);

        /** @brief Picks this frame's cards among @p instances' (@ref lit). */
        void update(std::span<const surface_cache_lighting_instance> instances);

        /** @brief The cards to light this frame, in the order @ref update picked them. */
        const std::vector<surface_cache_lit_card>& lit() const noexcept
        {
            return m_lit;
        }

    private:
        struct held
        {
            // The frame each card was last lit in, 0 for never.
            std::vector<uint64_t> lit_frame;
            uint64_t seen{0};
        };

        uint32_t m_budget{0};
        uint64_t m_frame{0};
        std::unordered_map<uint64_t, held> m_held;
        std::vector<surface_cache_lit_card> m_lit;
    };
} // namespace rendering_engine
