// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file decal_component.hpp
 * @brief Component that projects a decal from a node.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/decals/decal.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace rendering_engine
{
    struct asset_cache;
    struct render_world;
    struct texture_asset;
} // namespace rendering_engine

namespace runtime
{
    struct node;

    /**
     * @brief Gives a node a projected box decal
     *        (@c rendering_engine/decals/decal.hpp).
     *
     * Owns the decal's settings — its size, its maps, its tint and the
     * strengths it blends with, its sort order and its fades — and the
     * @ref rendering_engine::decal_proxy the renderer draws it from, which
     * lives in @c owner.scene()->world() and is named by a handle.
     * @ref on_attach creates the proxy and @ref on_destroy, called before the
     * component is freed with the node (or removed), destroys it.
     *
     * The node places the decal: its box is the unit box scaled by the
     * size, then by the node's world matrix, so the decal projects along the
     * node's forward (+X) and its image lies in the node's Y-Z plane, its
     * right the node's -Y and its up the node's +Z. A decal parented to a
     * moving node moves with it; one placed apart projects onto whatever
     * moves through its box. The settings are copied into the proxy at every
     * render extraction, and the box placed again when the node moved or the
     * size changed, so an edit made anywhere (an inspector, a script)
     * reaches the next frame. @ref on_active_changed hides the decal with
     * its node.
     *
     * The maps are shared texture assets. Scene files save each by the
     * path it was loaded from (@ref map_path), which @ref set_map loads
     * through the asset cache: the albedo as sRGB, the normal and surface
     * maps as linear data.
     */
    struct ALPHA_API decal_component
    {
        /** @brief The maps a decal reads, as @ref set_map and @ref map_path name them. */
        enum class map : uint8_t
        {
            albedo,
            normal,
            surface,
        };

        /** @brief A decal with the default settings and no maps. */
        decal_component() = default;

        /** @brief A decal with @p settings, whose maps are given as assets (no paths to save them by). */
        explicit decal_component(const rendering_engine::decal_settings& settings);

        /** @brief Creates the decal's proxy in @c owner.scene()->world(), if the node has a scene. */
        void on_attach(node& owner);

        /** @brief Destroys the decal's proxy. Called before the component is freed. */
        void on_destroy();

        /**
         * @brief Writes the settings and, when @p owner moved or the size
         *        changed, the box into the decal's proxy. Called once per
         *        frame by the render extraction; a component without a proxy
         *        does nothing.
         */
        void extract(const node& owner);

        /** @brief Hides the decal while its node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /** @brief The decal's settings, which every extraction copies into its proxy. */
        rendering_engine::decal_settings& settings() noexcept
        {
            return m_settings;
        }

        /** @copydoc settings() */
        const rendering_engine::decal_settings& settings() const noexcept
        {
            return m_settings;
        }

        /**
         * @brief Loads the file at @p path through @p cache as @p which map
         *        and keeps @p path to save it by; an empty path clears the
         *        map.
         *
         * @return false, leaving the map as it was, when the file does not
         *         load or there is no cache to load it with (logged).
         */
        bool set_map(map which, const std::string& path, rendering_engine::asset_cache* cache);

        /**
         * @brief Sets @p which map to @p texture, a texture asset the caller
         *        loaded, saved by @p path (empty: the map is not saved).
         */
        void set_map(map which, std::shared_ptr<rendering_engine::texture_asset> texture, std::string path = {});

        /** @brief The path @p which map was loaded from, or empty when it has none or was given as an asset. */
        const std::string& map_path(map which) const noexcept
        {
            return m_paths[static_cast<size_t>(which)];
        }

        /** @brief The texture asset of @p which map, or null for none. */
        const std::shared_ptr<rendering_engine::texture_asset>& map_texture(map which) const noexcept;

        /**
         * @brief The matrix that maps the unit box ([-0.5, 0.5] on each axis)
         *        onto the decal's box in the world, placed by @p owner, the
         *        node the component is attached to: what a tool draws the
         *        decal's gizmo from.
         */
        core::math::mat4 world_box(const node& owner) const;

        /** @brief The decal's proxy in its scene's world; invalid until attached. */
        rendering_engine::decal_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        rendering_engine::decal_settings m_settings{};

        // The paths the maps were loaded from, albedo, normal and surface.
        std::array<std::string, 3> m_paths{};

        // The world the proxy lives in (the owning scene's) and the proxy.
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::decal_proxy_handle m_proxy{};

        // The world-matrix stamp of the node, and the size, the box was last
        // placed from.
        render_pose_stamp m_placed{};
        core::math::vec3 m_placed_size{};
    };
} // namespace runtime
