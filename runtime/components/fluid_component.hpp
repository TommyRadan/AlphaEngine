// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fluid_component.hpp
 * @brief Component that runs a grid fluid, smoke and fire, at a node.
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <rendering_engine/volumes/fluid.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace rendering_engine
{
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct node;

    /**
     * @brief Gives a node a grid fluid (@c rendering_engine/volumes/fluid_simulation.hpp),
     *        which the renderer steps on the GPU and the volumetric fog pass
     *        marches.
     *
     * Owns the fluid's simulation settings (the grid, the forces and losses,
     * up to four sources and four obstacles, all in the node's space), how
     * its smoke looks, and the @ref rendering_engine::fluid_proxy the renderer
     * steps it from, which lives in @c owner.scene()->world(). The box of
     * cells stands on the node, centred across its X and Y. While it plays,
     * each frame's game time adds to what it has not simulated yet, and every
     * extraction hands the renderer the whole steps of
     * @ref rendering_engine::fluid_settings::time_step it holds (up to
     * @ref rendering_engine::max_fluid_steps_per_frame; the rest are dropped,
     * so a long frame slows the fluid rather than piling up work), so a paused
     * game holds the fluid still. @ref reset clears the grid to rest.
     */
    struct ALPHA_API fluid_component
    {
        /** @brief Creates the fluid's proxy in @c owner.scene()->world(), if the node has a scene. */
        void on_attach(node& owner);

        /** @brief Destroys the fluid's proxy. Called before the component is freed. */
        void on_destroy();

        /** @brief Adds the frame's game time to what the fluid has to simulate, while it plays. */
        void on_update(node& owner);

        /** @brief Writes the settings, the steps due and, when @p owner moved, its world matrix into the proxy. */
        void extract(const node& owner);

        /** @brief Hides and stops the fluid while its node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /** @brief The simulation's settings, which every extraction copies into the proxy. */
        rendering_engine::fluid_settings& settings() noexcept
        {
            return m_settings;
        }

        /** @copydoc settings() */
        const rendering_engine::fluid_settings& settings() const noexcept
        {
            return m_settings;
        }

        /** @brief How the smoke looks. */
        rendering_engine::fluid_look& look() noexcept
        {
            return m_look;
        }

        /** @copydoc look() */
        const rendering_engine::fluid_look& look() const noexcept
        {
            return m_look;
        }

        /** @brief Starts or resumes the simulation. */
        void play() noexcept
        {
            m_playing = true;
        }

        /** @brief Holds the simulation where it is; the fluid stays drawn. */
        void pause() noexcept
        {
            m_playing = false;
            m_pending = 0.0;
        }

        /** @brief Clears the grid to rest, empty, before its next step. */
        void reset() noexcept
        {
            ++m_reset_serial;
            m_pending = 0.0;
        }

        /** @brief Whether the simulation runs. */
        bool playing() const noexcept
        {
            return m_playing;
        }

        /** @brief Sets whether the simulation runs, as @ref play and @ref pause do. */
        void set_playing(bool playing) noexcept
        {
            if (playing)
            {
                play();
            }
            else
            {
                pause();
            }
        }

        /** @brief Whether the fluid is drawn and simulated at all. */
        bool enabled{true};

        /** @brief The steps handed to the renderer since the fluid was made or last reset. */
        std::uint64_t steps_run() const noexcept
        {
            return m_steps_run;
        }

        /** @brief The fluid's proxy in its scene's world; invalid until attached. */
        rendering_engine::fluid_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        rendering_engine::fluid_settings m_settings{};
        rendering_engine::fluid_look m_look{};
        bool m_playing{true};
        // Game time not yet simulated, seconds.
        double m_pending{0.0};
        std::uint64_t m_reset_serial{0};
        std::uint64_t m_steps_run{0};
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::fluid_proxy_handle m_proxy{};
        render_pose_stamp m_placed{};
    };
} // namespace runtime
