// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_listener_component.hpp
 * @brief Component that makes a node the audio subsystem's listener.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/audio_velocity.hpp>

namespace core
{
    struct audio;
}

namespace runtime
{
    struct node;
    struct scene_manager;

    /**
     * @brief Gives a node a candidate audio listener.
     *
     * Registers with @c core::audio (@ref on_attach) as a candidate for the
     * one active listener 3D playback is mixed against, and keeps its
     * world-space position, right axis and up axis in step with the node
     * (@ref sync, which the engine's audio stage runs once per frame, after
     * the transforms have settled). Arbitration is the audio subsystem's: among the
     * attached, enabled listeners the most recently attached wins, mirroring
     * camera arbitration's spirit (rendering_engine/camera/camera.hpp) but
     * without a priority ranking — so destroying or disabling the winner
     * (@ref on_destroy / @ref on_active_changed) promotes whichever
     * candidate attached before it, with no bookkeeping of its own.
     *
     * Holds only an opaque token and the mixer it registered with, taken
     * from its node's scene's services (no heap payload), which stay valid
     * across the component being relocated within its pool.
     */
    struct ALPHA_API audio_listener_component
    {
        audio_listener_component() = default;

        /** @brief Registers this node as a listener candidate. */
        void on_attach(node& owner);

        /**
         * @brief Pushes @p owner's world-space position, right axis and up
         *        axis to the audio subsystem, and its velocity over the
         *        @p delta_seconds of real time since the last sync (for
         *        Doppler; see @ref audio_velocity_tracker). Run by the
         *        engine's audio stage.
         */
        void sync(node& owner, double delta_seconds = 0.0);

        /** @brief Reports @p velocity, in metres a second, from now on in place of the measured one. */
        void set_velocity(const core::math::vec3& velocity) noexcept
        {
            m_velocity.set_explicit(velocity);
        }

        /** @brief Measures the velocity again from the node's movement. */
        void clear_velocity() noexcept
        {
            m_velocity.clear_explicit();
        }

        /** @brief Forgets the last position, so a teleport does not read as a burst of speed. */
        void reset_velocity() noexcept
        {
            m_velocity.reset();
        }

        /** @brief The velocity the last sync handed the mixer. */
        const core::math::vec3& velocity() const noexcept
        {
            return m_velocity.velocity();
        }

        /** @brief Unregisters the listener. */
        void on_destroy();

        /**
         * @brief Enables/disables this listener for arbitration when the
         *        owning node is enabled/disabled.
         *
         * Called by @ref node::set_active.
         */
        void on_active_changed(node& owner, bool active);

        /** @brief Whether this component currently holds a listener registration. */
        bool is_attached() const noexcept
        {
            return m_token != 0;
        }

        /** @brief The listener registration this component holds (a @c core::audio::listener_token); 0 for none. */
        std::uint32_t token() const noexcept
        {
            return m_token;
        }

    private:
        // The mixer of the engine whose scene the owner belongs to, taken in
        // on_attach; null before that, or without one.
        core::audio* m_audio{nullptr};
        std::uint32_t m_token{0}; // a core::audio::listener_token; 0 names none
        audio_velocity_tracker m_velocity;
    };

    /**
     * @brief Hands @p mixer the settled poses of every listener and source in
     *        @p scenes: what the engine's @c audio_poses system does each
     *        frame. The mix's origin moves to the active listener first
     *        (@c core::audio::set_origin), and every position is handed over
     *        relative to it, so a listener far from the world's origin hears
     *        the same gains and pans as one at it. The listeners' and the
     *        spatial sources' velocities, for Doppler, are measured over
     *        @p real_delta_seconds (zero for none).
     */
    ALPHA_API void sync_audio_poses(scene_manager& scenes, core::audio& mixer, double real_delta_seconds = 0.0);
} // namespace runtime
