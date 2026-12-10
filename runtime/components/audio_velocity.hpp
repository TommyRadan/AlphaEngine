// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_velocity.hpp
 * @brief The velocity of a sound's node, measured from its movement over
 *        real time, which the mixer's Doppler and an audio middleware's read.
 */

#pragma once

#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace runtime
{
    /**
     * @brief Measures a node's velocity as the distance it moved since the
     *        previous @ref measure over the real time between them: zero for
     *        its first measure, and for the first after a @ref reset (a
     *        teleport, a respawn), so a jump does not read as a burst of
     *        speed; or the velocity @ref set_explicit gave until it is cleared.
     */
    class audio_velocity_tracker
    {
    public:
        /** @brief The velocity of a node now at @p position, @p delta_seconds after the last measure. */
        core::math::vec3 measure(const core::math::dvec3& position, double delta_seconds) noexcept
        {
            core::math::vec3 velocity{};
            if (m_explicit)
            {
                velocity = m_velocity;
            }
            else if (m_measured && delta_seconds > 0.0)
            {
                const core::math::dvec3 moved = position - m_position;
                const double scale = 1.0 / delta_seconds;
                velocity = core::math::vec3{static_cast<float>(moved.x * scale),
                                            static_cast<float>(moved.y * scale),
                                            static_cast<float>(moved.z * scale)};
            }
            m_position = position;
            m_measured = true;
            m_velocity = velocity;
            return velocity;
        }

        /** @brief Forgets the last position: the next measure reads zero, as after a teleport. */
        void reset() noexcept
        {
            m_measured = false;
            if (!m_explicit)
            {
                m_velocity = {};
            }
        }

        /** @brief Reports @p velocity from now on in place of the measured one. */
        void set_explicit(const core::math::vec3& velocity) noexcept
        {
            m_explicit = true;
            m_velocity = velocity;
        }

        /** @brief Measures again from the next @ref measure on. */
        void clear_explicit() noexcept
        {
            m_explicit = false;
            m_measured = false;
        }

        /** @brief The velocity the last @ref measure gave (or the explicit one). */
        const core::math::vec3& velocity() const noexcept
        {
            return m_velocity;
        }

    private:
        core::math::dvec3 m_position{};
        core::math::vec3 m_velocity{};
        bool m_measured{false};
        bool m_explicit{false};
    };
} // namespace runtime
