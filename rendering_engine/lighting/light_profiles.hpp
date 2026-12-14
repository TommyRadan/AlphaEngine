// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file light_profiles.hpp
 * @brief The IES profiles the frame's lights are shaped by, each in a layer
 *        of one texture array the lit shaders read.
 *
 * Every enabled light that names a profile (@ref light_proxy::ies_profile)
 * has its table (assets/ies_profile.hpp) in a layer of the
 * @ref light_profile_atlas, an @c r32_float 2D array of
 * @ref assets::ies_table_width by @ref assets::ies_table_height layers, up
 * to @ref max_light_profiles of them, made with the first profile a light
 * names. @ref light_profile_layers decides which layer holds which table:
 * a table keeps its layer while any enabled light names it, is uploaded
 * once when it takes one, and gives it up the first frame no light names
 * it; past the capacity a light is drawn without its profile, with one
 * warning. The packing (lighting/packed_lights.hpp) writes each light's
 * layer into its GPU record, and @c light_profile in
 * @c shaders/include/lights.hlsli reads it there, the CPU twin being
 * @ref assets::sample_ies_table.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace assets
{
    struct ies_table;
}

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    struct light_proxy;

    /** @brief The most distinct profiles the frame's lights hold at once. */
    inline constexpr uint32_t max_light_profiles = 32;

    /** @brief Which layer of the profile atlas holds which table: see the file comment. */
    class ALPHA_API light_profile_layers
    {
    public:
        explicit light_profile_layers(uint32_t capacity = max_light_profiles);

        /**
         * @brief Gives every table @p lights name a layer, keeping the
         *        layers of the tables held the frame before and freeing
         *        those no light names; the tables that took a layer this
         *        call are @ref added. A table past the capacity gets none.
         */
        void update(std::span<const light_proxy* const> lights);

        /** @brief The layer holding @p table, or -1 for none (and for @c nullptr). */
        int32_t layer_of(const assets::ies_table* table) const noexcept;

        /** @brief The tables that took a layer at the last @ref update, with their layers. */
        struct added_table
        {
            std::shared_ptr<const assets::ies_table> table;
            uint32_t layer{0};
        };
        std::span<const added_table> added() const noexcept
        {
            return m_added;
        }

        /** @brief Whether the last @ref update met a table it had no layer for. */
        bool overflowed() const noexcept
        {
            return m_overflowed;
        }

        /** @brief How many layers hold a table. */
        uint32_t used() const noexcept;

        uint32_t capacity() const noexcept
        {
            return static_cast<uint32_t>(m_slots.size());
        }

    private:
        // A layer's table, held while a light names it.
        std::vector<std::shared_ptr<const assets::ies_table>> m_slots;
        std::vector<added_table> m_added;
        bool m_overflowed{false};
    };

    /** @brief The texture array of profile tables: see the file comment. */
    class ALPHA_API light_profile_atlas
    {
    public:
        explicit light_profile_atlas(gpu::device& device);
        ~light_profile_atlas();
        light_profile_atlas(const light_profile_atlas&) = delete;
        light_profile_atlas& operator=(const light_profile_atlas&) = delete;

        /**
         * @brief Gives the tables @p lights name their layers and uploads the
         *        ones new to the atlas, making the array with the first.
         */
        void update(std::span<const light_proxy* const> lights);

        /** @brief The array; invalid before any light names a profile. */
        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

        /** @brief Which layer holds which table. */
        const light_profile_layers& layers() const noexcept
        {
            return m_layers;
        }

    private:
        gpu::device* m_device;
        light_profile_layers m_layers;
        gpu::texture m_texture{};
        bool m_warned{false};
    };
} // namespace rendering_engine
