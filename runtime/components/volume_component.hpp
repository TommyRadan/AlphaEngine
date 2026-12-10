// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file volume_component.hpp
 * @brief Component that places a sparse volume, a NanoVDB grid of density
 *        and temperature, at a node.
 */

#pragma once

#include <memory>
#include <string>

#include <core/export.hpp>
#include <rendering_engine/volumes/volume.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace assets
{
    struct volume_asset;
} // namespace assets

namespace rendering_engine
{
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct engine_services;
    struct node;

    /**
     * @brief The grids of the NanoVDB file at @p path
     *        (@c assets/volume_grid.hpp), read through the VFS; the cook
     *        ships the file as it is, so cooked content reads the same path.
     *        Grids already loaded from @p path and still held are shared;
     *        @c nullptr, with the reason logged, for a file that cannot be
     *        read or is not one the engine reads.
     */
    ALPHA_API std::shared_ptr<const assets::volume_asset> load_volume(const std::string& path);

    /**
     * @brief Gives a node a sparse volume (@c rendering_engine/volumes/volume.hpp),
     *        which the volumetric fog pass marches.
     *
     * Owns the volume's settings — its grids, the density scale, the albedo,
     * the emission and the temperature's mapping to kelvin — and the
     * @ref rendering_engine::volume_proxy the renderer draws it from, which
     * lives in @c owner.scene()->world() and is named by a handle.
     * @ref on_attach creates the proxy and @ref on_destroy, called before the
     * component is freed with the node (or removed), destroys it.
     *
     * The node places the grids' world space: a voxel of the file lies where
     * the node's world matrix puts the point the file gives it, so the node
     * moves, turns and scales the volume. The settings are copied into the
     * proxy at every render extraction and the matrix when the node moved,
     * so an edit made anywhere reaches the next frame;
     * @ref on_active_changed hides the volume with its node. Scene files
     * save the grids by the path they were loaded from (@ref volume_path).
     */
    struct ALPHA_API volume_component
    {
        /** @brief Creates the volume's proxy in @c owner.scene()->world(), if the node has a scene. */
        void on_attach(node& owner);

        /** @brief Destroys the volume's proxy. Called before the component is freed. */
        void on_destroy();

        /** @brief Writes the settings and, when @p owner moved, its world matrix into the proxy. */
        void extract(const node& owner);

        /** @brief Hides the volume while its node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /** @brief The volume's settings, which every extraction copies into its proxy. */
        rendering_engine::volume_settings& settings() noexcept
        {
            return m_settings;
        }

        /** @copydoc settings() */
        const rendering_engine::volume_settings& settings() const noexcept
        {
            return m_settings;
        }

        /**
         * @brief Loads the NanoVDB file at @p path (@ref load_volume) as the
         *        volume's grids and keeps @p path to save it by; an empty path
         *        clears them.
         * @return false, leaving the grids as they were, when the file does not load.
         */
        bool set_volume(const std::string& path);

        /** @brief The path the grids were loaded from, empty for none. */
        const std::string& volume_path() const noexcept
        {
            return m_path;
        }

        /** @brief The volume's proxy in its scene's world; invalid until attached. */
        rendering_engine::volume_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        rendering_engine::volume_settings m_settings{};
        std::string m_path;
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::volume_proxy_handle m_proxy{};
        // The world-matrix stamp of the node the proxy was last placed from.
        render_pose_stamp m_placed{};
    };
} // namespace runtime
