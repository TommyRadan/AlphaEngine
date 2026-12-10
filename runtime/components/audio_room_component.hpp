// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_room_component.hpp
 * @brief Rooms and the portals between them, which sound travels through
 *        from a source in one room to a listener in another
 *        (runtime/components/audio_propagation.hpp).
 */

#pragma once

#include <string>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>

namespace runtime
{
    /**
     * @brief Makes its node a room: a box of @c half_extents along the node's
     *        axes. A spatial source and the listener in different rooms hear
     *        each other through the portals that join them
     *        (@ref audio_portal_component). With @c reverb on, the room is a
     *        reverb zone of its box as well, its preset on its bus, faded out
     *        across its blend distance beyond the box, as an
     *        @c audio_reverb_zone_component's is.
     */
    struct ALPHA_API audio_room_component
    {
        struct config
        {
            core::math::vec3 half_extents{5.0f, 5.0f, 2.0f};
            bool reverb{false};
            reverb_preset preset{reverb_preset::room};
            reverb_settings custom{};
            float blend_distance{1.0f};
            std::string bus{"effects"};
        };

        audio_room_component() = default;
        explicit audio_room_component(config cfg) : m_config{std::move(cfg)} {}

        /** @brief The room's reverb as a zone of its box, for the reverb zones' blend. */
        audio_reverb_zone_component::config reverb_zone() const;

        const config& configuration() const noexcept
        {
            return m_config;
        }
        config& configuration() noexcept
        {
            return m_config;
        }

    private:
        config m_config;
    };

    /**
     * @brief Makes its node a portal, an opening joining two rooms: a
     *        rectangle @c width wide along the node's Y axis and @c height
     *        tall along its Z axis, facing along its X axis, joining the room
     *        just in front of it to the room just behind it (half a metre
     *        either way). @c open, from 0 (shut) to 1, is how much sound it
     *        lets through, which a door's script sets; a shut portal joins
     *        nothing.
     */
    struct ALPHA_API audio_portal_component
    {
        struct config
        {
            float width{1.0f};
            float height{2.0f};
            float open{1.0f};
        };

        audio_portal_component() = default;
        explicit audio_portal_component(config cfg) : m_config{cfg} {}

        const config& configuration() const noexcept
        {
            return m_config;
        }
        config& configuration() noexcept
        {
            return m_config;
        }

        /** @brief Sets how open the portal is, 0 to 1. */
        void set_open(float open) noexcept;

        float open() const noexcept
        {
            return m_config.open;
        }

    private:
        config m_config;
    };
} // namespace runtime
