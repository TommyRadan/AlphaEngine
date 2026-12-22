// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_cache_plan.hpp
 * @brief Which tiles of the surface cache's atlas hold which cards, and
 *        which cards are captured this frame; device-free.
 *
 * Every placed, rigid mesh proxy whose mesh has surface cards
 * (assets/surface_cards.hpp) is an instance of the cache, keyed by its
 * handle. Each of its cards takes a square tile of the atlas, the power of
 * two over the card's longer side, from a buddy allocator
 * (passes/shadow_atlas.hpp's @ref shadow_atlas_allocator), the card filling
 * the tile's top-left @c width x @c height texels. An instance keeps its
 * tiles while it is listed frame after frame with the same revision (its
 * mesh and material); one that goes, or comes back with another revision,
 * gives them back, and is placed again.
 *
 * A card is captured once, when its instance takes its tiles: each frame
 * @ref surface_cache_plan::update lists the cards not yet captured, the
 * nearest instance's first, at most the budget of them, and counts them as
 * captured. An instance the atlas has no room for keeps no tile and is
 * tried again the next frame, after the nearer ones.
 */

#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <assets/surface_cards.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/passes/shadow_atlas.hpp>

namespace rendering_engine
{
    /**
     * @brief The orthographic projection a capture of @p card draws through,
     *        from the mesh's object space to clip space: the card's first
     *        tangent across x and its second down y, each over the card's
     *        box from -1 to 1, and the depth from the face it looks from (0)
     *        to the opposite face (1, unlike a view's reversed depth), each face moved out by a margin of a
     *        thousandth of the box's largest side, so a surface lying on a
     *        face is drawn.
     */
    ALPHA_API core::math::mat4 surface_card_projection(const assets::surface_card& card) noexcept;

    /** @brief One instance the cache is asked to hold this frame. */
    struct surface_cache_instance
    {
        /** @brief Its key: the proxy's handle, generation and index. */
        uint64_t key{0};
        /** @brief What its captures are made from; a new value captures it again. */
        uint64_t revision{0};
        /** @brief Its mesh's cards. */
        std::span<const assets::surface_card> cards;
        /** @brief How far it lies from the camera; the nearest are placed and captured first. */
        float distance{0.0f};
    };

    /** @brief A card to capture this frame into its tile. */
    struct surface_cache_capture
    {
        uint64_t key{0};
        /** @brief The card's index among its instance's cards. */
        uint32_t card{0};
        shadow_atlas_tile tile{};
    };

    /** @brief How many instances, cards and tiles the cache holds. */
    struct surface_cache_counts
    {
        uint32_t instances{0};
        uint32_t cards{0};
        /** @brief Texels of the atlas its tiles hold. */
        uint64_t texels{0};
        /** @brief Cards placed but not yet captured. */
        uint32_t pending{0};
        /** @brief Instances listed this frame that found no room. */
        uint32_t without_room{0};
    };

    /** @brief See the file comment. */
    class ALPHA_API surface_cache_plan
    {
    public:
        /**
         * @brief Frees every tile and sets the atlas up again:
         *        @p atlas_size texels a side, tiles of at least
         *        @p min_tile_size, at most @p capture_budget captures a frame.
         */
        void configure(uint32_t atlas_size, uint32_t min_tile_size, uint32_t capture_budget);

        /**
         * @brief Holds @p instances this frame: gives back the tiles of the
         *        instances not among them or of another revision, places
         *        the new ones nearest first and lists this frame's captures
         *        (@ref captures).
         */
        void update(std::span<const surface_cache_instance> instances);

        /** @brief The cards to capture this frame, in the order @ref update listed them. */
        const std::vector<surface_cache_capture>& captures() const noexcept
        {
            return m_captures;
        }

        /** @brief The tiles of the instance @p key, one per card, or empty when it holds none. */
        std::span<const shadow_atlas_tile> tiles(uint64_t key) const noexcept;

        /**
         * @brief How many of the instance @p key's cards, in order, have
         *        been listed for capture since it took its tiles (0 when it
         *        holds none).
         */
        uint32_t captured(uint64_t key) const noexcept;

        surface_cache_counts counts() const noexcept;

        uint32_t atlas_size() const noexcept
        {
            return m_allocator.atlas_size();
        }

    private:
        struct entry
        {
            uint64_t revision{0};
            std::vector<shadow_atlas_tile> tiles;
            // How many of its cards, in order, were captured.
            uint32_t captured{0};
            uint64_t seen{0};
        };

        void release(entry& held);

        shadow_atlas_allocator m_allocator;
        uint32_t m_budget{0};
        uint64_t m_frame{0};
        uint32_t m_without_room{0};
        std::unordered_map<uint64_t, entry> m_entries;
        std::vector<surface_cache_capture> m_captures;
    };
} // namespace rendering_engine
