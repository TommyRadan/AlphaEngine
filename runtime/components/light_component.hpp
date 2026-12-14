// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file light_component.hpp
 * @brief Component that binds a light source to a node.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <core/export.hpp>
#include <rendering_engine/lighting/light.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace assets
{
    struct ies_table;
}

namespace rendering_engine
{
    struct material;
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct node;
    struct engine_services;

    /**
     * @brief The IES profile at @p path (assets/ies_profile.hpp) baked into
     *        its table: in cooked content the table the cook wrote, which
     *        @p services' asset database names in place of the source,
     *        otherwise the LM-63 file parsed and baked. A table already
     *        loaded from @p path and still held is shared; @c nullptr, with
     *        the reason logged, for a file that cannot be read or is not a
     *        profile.
     */
    ALPHA_API std::shared_ptr<const assets::ies_table> load_ies_profile(const std::string& path,
                                                                        const engine_services* services);

    /**
     * @brief Gives a node a light source.
     *
     * Owns the light's settings — a @ref rendering_engine::light of any kind,
     * on the heap — and the @ref rendering_engine::light_proxy the renderer
     * lights the frame with, which lives in @c owner.scene()->world() and is
     * named by a handle. @ref on_attach creates the proxy (enabled when the
     * settings are) and @ref on_destroy — called before the component is
     * freed with the node (or removed) — destroys it.
     *
     * The proxy follows the node through @ref extract, which the world's
     * render extraction (@ref runtime::extract_render_proxies) calls once per
     * frame, after every update has moved the nodes: a point light sits at
     * the node's world translation, a directional light travels along the
     * node's world forward — the +X axis of the engine convention
     * (core/math/math.hpp), so an identity-oriented node shines horizontally
     * and @c node::look_at aims it — and a spot light follows both (see
     * @ref rendering_engine::place_light). An ambient light has no spatial
     * term. The pose is only re-derived when the node's world matrix changed,
     * while the settings are copied every frame, so an edit made anywhere
     * (the inspector, a script) reaches the next frame.
     *
     * @ref on_active_changed enables / disables the light with its node, so a
     * disabled subtree stops lighting (and shadowing) the scene as well as
     * stopping its updates. The settings' own enabled flag, toggled directly,
     * takes effect at the next extraction.
     */
    struct ALPHA_API light_component
    {
        /** @brief Empty component — owns no light. */
        light_component() = default;

        /** @brief Takes ownership of @p light, which gets its proxy on attach. */
        explicit light_component(std::unique_ptr<rendering_engine::light> light);

        /**
         * @brief Creates the light's proxy in @c owner.scene()->world(), if
         *        the component owns a light and the node has a scene.
         *
         * Called by @ref node::add_component, once, right after the
         * component is attached. The proxy joins the world's enabled lights
         * at the end when the settings are enabled.
         */
        void on_attach(node& owner);

        /** @brief Destroys the light's proxy. Called before the component is freed. */
        void on_destroy();

        /**
         * @brief Writes the settings and, when @p owner moved, the pose into
         *        the light's proxy. Called once per frame by the render
         *        extraction; a component without a proxy does nothing.
         */
        void extract(const node& owner);

        /**
         * @brief Takes the light out of the world's enabled lights when the
         *        owning node is disabled, and puts it back at the end when
         *        re-enabled.
         *
         * Called by @ref node::set_active. The settings are untouched but for
         * their enabled flag; see @ref rendering_engine::light::set_enabled.
         */
        void on_active_changed(node& owner, bool active);

        /** @brief The owned light's settings, or @c nullptr for an empty component. */
        rendering_engine::light* get() const noexcept
        {
            return m_light.get();
        }

        /**
         * @brief Shapes a point or spot light by the IES profile at @p path
         *        (@ref load_ies_profile), oriented by the node: its nadir
         *        along the node's forward (+X) axis and its horizontal angle 0
         *        along its +Y axis. An empty @p path clears it; a path that
         *        does not load leaves the light without one and returns
         *        false. Other kinds of light keep the profile and ignore it.
         */
        bool set_ies_profile(const std::string& path, const engine_services* services);

        /** @brief The path of the IES profile the light is shaped by; empty for none. */
        const std::string& ies_profile_path() const noexcept
        {
            return m_ies_profile_path;
        }

        /**
         * @brief Multiplies a spot, point or directional light's colour by
         *        the light function graph at @p path (a material graph of the
         *        light-function domain under the content's @c shaders/, by
         *        path or GUID; assets/material_graph.hpp), drawn over the
         *        light's space (rendering_engine/lighting/light_functions.hpp):
         *        its template registered with @p services' renderer and an
         *        instance of it made at its parameters' defaults. An empty
         *        @p path clears it; a path that does not register, or names a
         *        surface graph, leaves the light without one and returns
         *        false.
         */
        bool set_light_function(const std::string& path, const engine_services* services);

        /** @brief The path of the light function the light is shaped by; empty for none. */
        const std::string& light_function_path() const noexcept
        {
            return m_light_function_path;
        }

        /** @brief The instance of the light function, whose parameters a game may set; null for none. */
        const std::shared_ptr<rendering_engine::material>& light_function() const noexcept
        {
            return m_light_function;
        }

        /** @brief The metres of a directional light's plane one tile of its light function covers. */
        float light_function_size() const noexcept
        {
            return m_light_function_size;
        }

        void set_light_function_size(float size) noexcept
        {
            m_light_function_size = size > 0.0f ? size : m_light_function_size;
        }

        /** @brief The light's proxy in its scene's world; invalid until attached. */
        rendering_engine::light_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        std::unique_ptr<rendering_engine::light> m_light;

        // The IES profile the light is shaped by and the path it was
        // loaded from.
        std::shared_ptr<const assets::ies_table> m_ies_profile;
        std::string m_ies_profile_path;

        // The light function's instance, the path it was registered from
        // and a directional light's tile size.
        std::shared_ptr<rendering_engine::material> m_light_function;
        std::string m_light_function_path;
        float m_light_function_size{10.0f};

        // The world the proxy lives in (the owning scene's) and the proxy.
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::light_proxy_handle m_proxy{};

        // The world-matrix stamp of the node the proxy was last placed from.
        render_pose_stamp m_placed{};
    };
} // namespace runtime
