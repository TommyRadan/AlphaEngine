// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file decal_atlas_layers.hpp
 * @brief Which set of layers of the decal atlas holds which decal maps:
 *        the device-free bookkeeping of @ref decal_atlas, unit-tested. A
 *        "layer" here is one set, three layers of the atlas's array.
 */

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine
{
    /**
     * @brief The maps a decal projects, as the atlas tells them apart: one
     *        identity per map (albedo, normal, surface; null for none).
     */
    struct decal_atlas_key
    {
        std::array<const void*, 3> maps{};

        constexpr bool operator==(const decal_atlas_key& other) const noexcept = default;
    };

    /**
     * @brief The layers of the decal atlas and the decal maps each holds.
     *
     * Every distinct set of maps (@ref decal_atlas_key) the frame's decals
     * project takes one layer, shared by every decal projecting the same
     * set. A layer is marked for drawing when it is first given out and
     * whenever one of its maps reports another version (a texture that
     * finished loading, streamed or reloaded), and is freed once no decal
     * has asked for it for a while, after which a new set reuses it, the
     * lowest free layer first. The caller keeps the maps alive while their
     * layer is live, so a map's identity cannot name another map meanwhile.
     */
    struct ALPHA_API decal_atlas_layers
    {
        /** @brief Marks no layer: a layer number no set is given. */
        static constexpr uint32_t no_layer = ~0u;

        /**
         * @brief The layer holding @p key, given out now if no layer does,
         *        and marked for drawing when it is new or @p versions differ
         *        from the versions it was drawn from. Records @p frame as
         *        its last use.
         */
        uint32_t acquire(const decal_atlas_key& key, const std::array<uint64_t, 3>& versions, uint64_t frame);

        /**
         * @brief Frees every live layer whose last use is more than
         *        @p max_idle frames before @p frame, appending each to
         *        @p freed.
         */
        void retire(uint64_t frame, uint64_t max_idle, std::vector<uint32_t>& freed);

        /** @brief Marks every live layer for drawing, as a new atlas needs. */
        void mark_all_dirty() noexcept;

        /** @brief Replaces @p out with the layers marked for drawing, ascending, and clears their marks. */
        void take_dirty(std::vector<uint32_t>& out);

        /** @brief The layers the atlas must hold: one past the highest live layer. */
        uint32_t layer_count() const noexcept;

        /** @brief How many layers hold a set of maps. */
        uint32_t live_count() const noexcept;

        /** @brief The maps @p layer holds, or an empty key for a free layer. */
        decal_atlas_key key(uint32_t layer) const noexcept;

    private:
        struct entry
        {
            decal_atlas_key key{};
            std::array<uint64_t, 3> versions{};
            uint64_t last_used{0};
            bool live{false};
            bool dirty{false};
        };

        std::vector<entry> m_entries;
    };
} // namespace rendering_engine
