// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct grid_material;
    struct mesh_asset;
    struct render_world;
    struct renderer;
} // namespace rendering_engine

namespace rendering_engine::debug_draw
{
    /**
     * @brief The editor's CAD-style ground grid, unbounded.
     *
     * Unlike the finite line grid of @ref debug_draw::grid it is a mesh
     * proxy the scene pass draws: a single fullscreen triangle fronts the
     * analytic @ref grid_material, whose fragment shader reconstructs the
     * ground plane (z = 0, the engine is Z-up), draws minor / major lines
     * plus the coloured world axes, fades with distance and depth-tests
     * against the scene, so it stretches to the horizon and is occluded by
     * scene geometry. The proxy sits at the world origin, on
     * @ref layer_editor, with no bounds (it is never culled) and no shadow.
     *
     * While temporal AA runs the scene pass would draw it through the
     * jittered view, and its one-pixel lines would shimmer: the renderer
     * then puts it in its after-resolve mode (@ref set_after_resolve), where
     * its proxy is hidden from the scene pass and @ref grid_pass draws the
     * same grid after the TAA resolve, unjittered. The renderer creates
     * one in tools builds, hidden unless @c graphics_settings::ground_grid
     * is on; a tool's Helpers panel shows and hides it (@ref set_visible),
     * in either mode.
     */
    struct ALPHA_API infinite_grid
    {
        /**
         * @brief A grid drawn through @p owner.
         *
         * @p fade_distance is the world-space radius past which the grid
         * has fully faded. It is baked into the grid template's shader, so
         * the grid builds its own material on a template for that distance
         * through @p owner's @ref renderer::create_grid_material (the
         * shaders are served from the SPIR-V cache after the first
         * compile), its vertex buffer on @p owner's device and its proxy in
         * @p owner's world. It must go before @p owner's @ref renderer::quit.
         */
        explicit infinite_grid(renderer& owner, float fade_distance = 100.0f);
        ~infinite_grid();

        infinite_grid(const infinite_grid&) = delete;
        infinite_grid& operator=(const infinite_grid&) = delete;

        /** @brief Shows or hides the grid; the grid starts hidden, or shown through the
         *        ground_grid graphics setting. */
        void set_visible(bool visible);

        /** @brief Whether the grid is drawn. */
        bool is_visible() const noexcept
        {
            return m_visible;
        }

        /**
         * @brief Whether @ref grid_pass draws the grid after the temporal-AA
         *        resolve (@p after_resolve) or the scene pass draws its
         *        proxy; the renderer sets it while temporal AA runs. The
         *        grid starts drawn by the scene pass.
         */
        void set_after_resolve(bool after_resolve);

        /** @brief The world-space radius past which the grid has fully faded. */
        float fade_distance() const noexcept
        {
            return m_fade_distance;
        }

    private:
        // The material (and the grid template it keeps alive) at this
        // grid's fade distance, and the fullscreen triangle it draws;
        // released with the grid, before the device.
        std::unique_ptr<grid_material> m_material;
        std::shared_ptr<mesh_asset> m_mesh;

        // Shows and hides the proxy and enables the grid pass, as the two
        // flags below say.
        void apply_visibility();

        // The renderer the grid is drawn through, and its proxy in the
        // renderer's world.
        renderer* m_owner{nullptr};
        render_world* m_world{nullptr};
        mesh_proxy_handle m_proxy{};
        float m_fade_distance{100.0f};
        bool m_visible{false};
        bool m_after_resolve{false};
    };
} // namespace rendering_engine::debug_draw
