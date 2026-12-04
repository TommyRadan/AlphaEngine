// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_layers.hpp
 * @brief Collision layers: the 32 layers a body, a trigger or a character
 *        is on, their names, and the matrix of which pairs of layers meet.
 *
 * Every collider and character is on one layer, 0 to 31
 * (@ref collider_settings::layer, @ref character_settings::layer; a body
 * with a rigidbody and no collider is on layer 0). Two bodies collide, a
 * trigger reports a body overlapping it and a character is stopped by a
 * body only when the matrix lets their layers meet; by default every pair
 * does. The same layer is what a query's layer mask selects
 * (@ref world::raycast and the other queries). A layer outside 0 to 31
 * meets every layer and is in no mask but @ref world::all_layers.
 *
 * A project sets the layers in the @c physics section of its settings
 * (runtime/physics/physics_settings.hpp), and code sets them on the world
 * with @ref world::set_layers.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace runtime::physics
{
    /** @brief The named layers and which pairs of them collide. */
    struct ALPHA_API collision_layers
    {
        /** @brief How many layers there are; a layer is 0 to @c count - 1. */
        static constexpr std::uint32_t count = 32;

        /** @brief Every pair meets, and no layer has a name. */
        collision_layers() noexcept;

        /** @brief Whether bodies on layers @p a and @p b meet; always for a layer outside 0 to 31. */
        bool collides(std::uint32_t a, std::uint32_t b) const noexcept
        {
            return a >= count || b >= count || (m_masks[a] & (std::uint32_t{1} << b)) != 0;
        }

        /** @brief Makes layers @p a and @p b meet or not, both ways round; ignores a layer outside 0 to 31. */
        void set_collides(std::uint32_t a, std::uint32_t b, bool collide) noexcept;

        /**
         * @brief The layers that meet layer @p layer, bit @c 1 << b for each
         *        layer @c b; every bit for a layer outside 0 to 31.
         */
        std::uint32_t mask(std::uint32_t layer) const noexcept
        {
            return layer < count ? m_masks[layer] : ~std::uint32_t{0};
        }

        /** @brief The name of @p layer, empty when it has none or is outside 0 to 31. */
        std::string_view name(std::uint32_t layer) const noexcept;

        /** @brief Names @p layer (ignored outside 0 to 31); an empty name takes its name away. */
        void set_name(std::uint32_t layer, std::string name);

        /**
         * @brief The layer @p name refers to: the layer of that name, else a
         *        layer's number written out (@c "3"), or @c std::nullopt.
         */
        std::optional<std::uint32_t> find(std::string_view name) const noexcept;

        bool operator==(const collision_layers&) const = default;

    private:
        std::array<std::uint32_t, count> m_masks;
        std::array<std::string, count> m_names;
    };
} // namespace runtime::physics
