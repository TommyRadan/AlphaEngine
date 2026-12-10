// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file water_component.hpp
 * @brief Component that makes a node a water surface: a lake or an ocean.
 */

#pragma once

#include <memory>
#include <optional>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/water/water_material.hpp>
#include <rendering_engine/water/water_renderer.hpp>
#include <rendering_engine/water/water_waves.hpp>

namespace rendering_engine
{
    struct material;
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct engine_services;
    struct node;

    /**
     * @brief Makes its node a water surface: a lake, a rectangle @ref size
     *        metres across centred on the node in its XY plane, or an
     *        ocean, water to the horizon at the node's height; either moved
     *        by up to four Gerstner waves and drawn with the water material
     *        (rendering_engine/water/water_material.hpp).
     *
     * The waves run in the world's XY plane, about the still surface at the
     * height of the node's origin, which is meant to be turned about its Z
     * axis alone. The queries (@ref surface_at, @ref height_at) find the
     * surface at the simulation's clock (@ref clock_of), for the physics
     * and the scripts to float things on it; each frame draws it at the
     * time the blend between the last two fixed steps stands for, as the
     * bodies floating on it are drawn, so it keeps time with them.
     *
     * The render extraction (@ref extract) brings the surface in
     * @c owner.scene()->world() up to the active camera each frame: on the
     * first, it makes the water's material instance (registering the water
     * template with the renderer's material library on the first water),
     * and on any frame it writes the waves and the look set since the last,
     * and the clock the frame draws at.
     * @ref on_destroy, called before the component is freed with its node
     * (or removed), removes the surface.
     */
    struct ALPHA_API water_component
    {
        water_component();
        ~water_component();

        water_component(water_component&&) noexcept;
        water_component& operator=(water_component&&) noexcept;
        water_component(const water_component&) = delete;
        water_component& operator=(const water_component&) = delete;

        /** @brief A water surface with this one's settings, which builds its own grid and material. */
        water_component clone() const;

        /** @brief Notes the node's scene's render world, which the surface goes into. */
        void on_attach(node& owner);

        /** @brief Removes the surface. Called before the component is freed. */
        void on_destroy();

        /**
         * @brief Brings the surface up to the active camera of the node's
         *        scene, after writing what changed since the last call to
         *        its material. Called once per frame by the render
         *        extraction; a water surface with no render world, GPU or
         *        renderer does nothing.
         */
        void extract(const node& owner);

        /** @brief Hides the surface while the node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /** @brief Whether it is a lake or an ocean. */
        rendering_engine::water_body body{rendering_engine::water_body::lake};

        /** @brief A lake's sides in metres, in its node's X and Y; an ocean draws a square of side @c size.x around
         * the camera. */
        core::math::vec2 size{32.0f, 32.0f};

        /** @brief The spacing of the grid the surface is drawn on, in metres: a lake's throughout, an ocean's near
         * the camera. */
        float cell_size{0.5f};

        /** @brief The waves, each off at an amplitude of 0. */
        rendering_engine::water_wave_set waves{};

        /** @brief How the surface looks, besides its waves. */
        rendering_engine::water_look look{};

        /**
         * @brief The water's density in kilograms per cubic metre, which
         *        the bodies floating in it displace
         *        (@c runtime::buoyancy_component).
         */
        float density{1000.0f};

        /**
         * @brief Whether the world point (@p x, @p y), in doubles as world
         *        positions are, lies over the water,
         *        with @p owner, the node the component is attached to,
         *        placing it: anywhere for an ocean, within its rectangle for
         *        a lake.
         */
        bool covers(const node& owner, double x, double y) const;

        /**
         * @brief The surface over the world point (@p x, @p y) at @p time
         *        seconds of the simulation's clock, with @p owner placing it:
         *        its height in the world and its normal; nothing off a lake.
         */
        std::optional<rendering_engine::water_surface_sample>
        surface_at(const node& owner, double x, double y, double time) const;

        /** @brief @ref surface_at now, at the time of the simulation's clock (@ref clock_of). */
        std::optional<rendering_engine::water_surface_sample> surface_at(const node& owner, double x, double y) const;

        /** @brief The surface's height in the world over the world point (@p x, @p y) now; nothing off a lake. */
        std::optional<float> height_at(const node& owner, double x, double y) const;

        /**
         * @brief The seconds of the simulation's clock of @p owner's engine:
         *        the game time its fixed steps have reached
         *        (@c core::time::fixed_time), 0 without one. It stands still
         *        while the game is paused, as the bodies floating on the
         *        water do.
         */
        static double clock_of(const node& owner);

        /** @brief The surface in its scene's render world. */
        const rendering_engine::water_renderer& renderer() const noexcept
        {
            return m_renderer;
        }

        /** @brief The water's material instance, null before the first extraction. */
        rendering_engine::material* material_instance() const noexcept
        {
            return m_material.get();
        }

    private:
        // Makes the material on the first call, then writes the waves and
        // the look when they changed.
        void prepare(const engine_services& services);

        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::water_renderer m_renderer;
        std::unique_ptr<rendering_engine::material> m_material;
        bool m_material_failed{false};
        std::optional<rendering_engine::water_wave_set> m_applied_waves;
        std::optional<rendering_engine::water_look> m_applied_look;
    };
} // namespace runtime
