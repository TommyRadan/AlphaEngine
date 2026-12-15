// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_panel_component.hpp
 * @brief Component that puts a UI document in the world: drawn into a
 *        render texture and shown on a quad at its node.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/ui_proxy.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace rendering_engine
{
    class render_texture;
    struct mesh_asset;
    struct render_world;
    struct standard_material;
} // namespace rendering_engine

namespace runtime
{
    struct node;
    struct ui_instance;

    /**
     * @brief Makes its node a world panel: a screen in the level, a sign or
     *        a terminal, showing the UI document @ref document.
     *
     * The document is laid out in a render texture of @ref width by
     * @ref height pixels (@c rendering_engine::render_texture), its points
     * @ref scale pixels each, as a screen document is in the drawable; the
     * renderer draws its widgets into the texture at the head of each frame
     * (@c rendering_engine::ui_canvas), over @ref background, and the panel
     * shows the texture on a quad standing in its node's Y-Z plane, facing
     * the node's +X axis, @ref size metres along Y and as tall as the
     * texture's aspect makes it along Z, centred on the node. The quad is
     * drawn with a standard material: unlit (the texture as its emission
     * over a black, non-reflecting surface) or @ref lit (the texture as its
     * albedo), one-sided or @ref two_sided.
     *
     * The quad is opaque: the background's alpha stays in the texture but
     * nothing shows through. The texture has a single level, so a panel seen
     * from far away aliases as any unfiltered texture would. An unlit panel's
     * emission goes through the view's exposure, tonemapping and bloom as
     * any surface's light does, so its colours are those of a lit scene's
     * surfaces, not the screen UI's exactly.
     *
     * The panel builds itself as it is attached: its document's widgets as
     * nodes under a node of their own beneath its node, @c ui_panel_widgets,
     * which is transient (@c node::is_transient: a scene file, a prefab and
     * a clone leave it out, and the panel builds it again), as
     * @c runtime::instantiate_ui does, held in that node's
     * @c ui_document_component; and, in a scene of a running engine (one
     * whose services name a GPU device, a renderer and an asset cache), the
     * texture, the canvas and the quad's proxy and material. The document's
     * widgets draw only into the texture; the pointer reaches them through
     * the camera's ray onto the quad (@c runtime::ui_pointer,
     * runtime/ui_world_pointer.hpp), the focus and the navigation while the
     * panel is active (@c ui_pointer::activate_panel), and Lua's
     * @c on_click and @c on_hover handlers pass them by. The settings are read as
     * it builds, so a tool edits one by replacing the component with a copy
     * that takes the new value (each field is construct-only), and code sets
     * them and calls @ref rebuild. Disabling the node hides the quad and
     * stops drawing the texture; @ref on_destroy releases what the panel
     * made.
     */
    struct ALPHA_API ui_panel_component
    {
        ui_panel_component();
        ~ui_panel_component();
        ui_panel_component(ui_panel_component&&) noexcept;
        ui_panel_component& operator=(ui_panel_component&&) noexcept;
        ui_panel_component(const ui_panel_component&) = delete;
        ui_panel_component& operator=(const ui_panel_component&) = delete;

        /** @brief A panel with this one's settings, which builds its own texture, quad and widgets. */
        ui_panel_component clone() const;

        /** @brief Builds the panel at @p owner (see the type's description). */
        void on_attach(node& owner);

        /** @brief Releases the quad, the canvas, the texture and the widgets. Called before the component is freed. */
        void on_destroy();

        /** @brief Shows (@p active) or hides the quad with its node. */
        void on_active_changed(node& owner, bool active);

        /** @brief Places the quad at @p owner when it moved. Called once per frame by the render extraction. */
        void extract(const node& owner);

        /**
         * @brief Builds the panel again at @p owner from its settings as they
         *        are now: a new texture, quad and widgets in place of the old,
         *        whose nodes are destroyed through the scene's deferred
         *        commands.
         */
        void rebuild(node& owner);

        /** @brief The UI document, a @c .ui.json asset; empty for none. */
        std::string document;
        /** @brief The texture's width in pixels, at least 1. */
        uint32_t width{512};
        /** @brief The texture's height in pixels, at least 1. */
        uint32_t height{512};
        /** @brief The quad's width in metres, along its node's Y axis. */
        float size{1.0f};
        /** @brief The pixels a point of the document's styles takes. */
        float scale{1.0f};
        /** @brief Whether the scene's lights light the panel; unlit, it shows its pixels as they are. */
        bool lit{false};
        /** @brief Whether the quad shows from behind as well. */
        bool two_sided{false};
        /** @brief The colour the texture is cleared to before the widgets draw, linear (the quad is opaque). */
        core::math::vec4 background{0.0f, 0.0f, 0.0f, 1.0f};
        /** @brief The font of a label whose document gives none; empty for the engine's. */
        std::string font;

        /** @brief The quad's size in metres: @ref size along Y, and its height along Z by the texture's aspect. */
        core::math::vec2 world_size() const noexcept;

        /**
         * @brief The quad's matrix in its node's space: the unit plane of
         *        @c assets::mesh_generators (in XY, facing +Z) turned to
         *        stand in the node's Y-Z plane facing +X, its width along +Y
         *        and its top towards +Z, and scaled to @p world_size.
         */
        static core::math::mat4 quad_matrix(const core::math::vec2& world_size) noexcept;

        /** @brief The widgets the panel built, by name; null before it is built. */
        const std::shared_ptr<ui_instance>& instance() const noexcept
        {
            return m_instance;
        }

        /** @brief The texture the document is drawn into; null before the panel is built. */
        const std::shared_ptr<rendering_engine::render_texture>& texture() const noexcept
        {
            return m_texture;
        }

        /** @brief The canvas the document's widgets draw into; invalid before the panel is built. */
        rendering_engine::ui_canvas_handle canvas() const noexcept
        {
            return m_canvas;
        }

        /** @brief The node the widgets are built under; null before the panel is built or without a document. */
        node* widgets_root() const noexcept
        {
            return m_root.get();
        }

        /** @brief The quad's size in metres as it was built (@ref world_size then). */
        core::math::vec2 built_size() const noexcept
        {
            return m_built_size;
        }

        /** @brief The quad's mesh proxy; invalid while it has none. */
        rendering_engine::mesh_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        // Builds the texture, canvas, material, quad and widgets at @p owner.
        void build(node& owner);
        // Releases the quad, the canvas, the material and the texture, and destroys the widgets' nodes.
        void release();
        void create_proxy(const node& owner);
        void destroy_proxy();

        rendering_engine::render_world* m_world{nullptr};
        std::shared_ptr<rendering_engine::render_texture> m_texture;
        rendering_engine::ui_canvas_handle m_canvas{};
        std::shared_ptr<rendering_engine::standard_material> m_material;
        std::shared_ptr<const rendering_engine::mesh_asset> m_mesh;
        rendering_engine::mesh_proxy_handle m_proxy{};
        render_pose_stamp m_placed{};
        std::shared_ptr<ui_instance> m_instance;
        // The panel's node, and the transient node its widgets are built under.
        node* m_owner{nullptr};
        node_handle m_root{};
        // The quad's size and the background as built.
        core::math::vec2 m_built_size{1.0f, 1.0f};
        core::math::vec4 m_background{0.0f, 0.0f, 0.0f, 1.0f};
        bool m_active{true};
    };
} // namespace runtime
