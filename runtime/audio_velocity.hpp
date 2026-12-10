// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_velocity.hpp
 * @brief The velocity a sound's node moves at, measured from its positions
 *        over real time, which the Doppler shift takes: the engine's mixer
 *        through the @c audio_poses system, a middleware through its driver.
 */

#pragma once

#include <cstdint>

#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace runtime
{
    /**
     * @brief Measures a node's velocity as the distance it moved since the
     *        previous @ref measure over the real time between them, or
     *        reports a velocity game code set in its place.
     *
     * A node that jumps (a teleport, a respawn) would read as fast for one
     * frame: @ref reset makes the next measurement start afresh, at rest.
     * @ref set holds an explicit velocity (a vehicle's own, a projectile's)
     * until @ref measure_again goes back to measuring.
     */
    class audio_velocity
    {
    public:
        /**
         * @brief Takes the node's world @p position, @p real_delta_seconds
         *        after the previous one, and returns its velocity: the
         *        explicit one while @ref set holds one, else the distance
         *        moved over the time, and zero for the first position after
         *        construction or @ref reset, or for no time passed.
         */
        core::math::vec3 measure(const core::math::dvec3& position, double real_delta_seconds) noexcept
        {
            if (m_has_explicit)
            {
                m_velocity = m_explicit;
            }
            else if (m_has_previous && real_delta_seconds > 0.0)
            {
                m_velocity = static_cast<core::math::vec3>((position - m_previous) / real_delta_seconds);
            }
            else if (!m_has_previous)
            {
                m_velocity = core::math::vec3{0.0f, 0.0f, 0.0f};
            }
            m_previous = position;
            m_has_previous = true;
            return m_velocity;
        }

        /** @brief Starts measuring afresh from the next position, which reads as at rest. */
        void reset() noexcept
        {
            ++m_resets;
            m_has_previous = false;
            m_velocity = core::math::vec3{0.0f, 0.0f, 0.0f};
        }

        /** @brief Reports @p velocity, in metres a second, in place of a measured one until @ref measure_again. */
        void set(const core::math::vec3& velocity) noexcept
        {
            m_explicit = velocity;
            m_has_explicit = true;
            m_velocity = velocity;
        }

        /** @brief Goes back to measuring the velocity, from the next position, which reads as at rest. */
        void measure_again() noexcept
        {
            m_has_explicit = false;
            reset();
        }

        /** @brief Whether @ref set holds an explicit velocity. */
        bool is_explicit() const noexcept
        {
            return m_has_explicit;
        }

        /** @brief How many times @ref reset ran, so another measurement of the same node can follow it. */
        std::uint32_t resets() const noexcept
        {
            return m_resets;
        }

        /** @brief The velocity the last @ref measure gave, or the one @ref set set since. */
        const core::math::vec3& velocity() const noexcept
        {
            return m_velocity;
        }

    private:
        core::math::dvec3 m_previous{};
        core::math::vec3 m_velocity{0.0f, 0.0f, 0.0f};
        core::math::vec3 m_explicit{0.0f, 0.0f, 0.0f};
        bool m_has_previous{false};
        bool m_has_explicit{false};
        std::uint32_t m_resets{0};
    };
} // namespace runtime
