// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_anchor_component.hpp
 * @brief Component that shows a UI document on the screen at its node's place
 *        in the world: a name over a character's head, an objective marker.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/ui_anchor.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct node;
    struct ui_instance;

    /** @brief What hides an anchored document behind something in the world. */
    enum class ui_anchor_occlusion : uint8_t
    {
        /** @brief Nothing: it shows through what lies in front of its point. */
        none,
        /** @brief A ray through the physics world from the camera's eye to its point (with the engine's physics). */
        physics,
    };

    /**
     * @brief Shows the UI document @ref document on the screen where its
     *        node, raised by @ref offset in world axes, is drawn: a nameplate,
     *        a health bar, an objective marker.
     *
     * The document is laid out in a box of @ref box points at the screen's
     * UI scale, as a screen document is in the drawable, and each frame, in
     * the render extraction before the documents are restyled, the point is
     * projected through the active camera (@c runtime::project_ui_anchor)
     * and the box carried there, its @ref pivot on the point, scaled by its
     * distance (@ref settings: @c reference_distance and the scale's
     * limits), hidden behind the camera or past @c max_distance, or held at
     * the screen's edge with @c clamp_to_edge. With @ref occlusion
     * @c physics, a physics ray from the camera's eye to the point that a
     * body blocks (the bodies of the node and of the nodes above it aside)
     * fades it to @ref occluded_opacity; it fades in and out over
     * @ref fade_time seconds of real time.
     *
     * Its widgets are built as it is attached, under a transient node of their
     * own beneath its node (@c node::is_transient: a scene file, a prefab
     * and a clone leave them out), held in that node's
     * @c ui_document_component; the screen's pointer and focus pass them by
     * while it is hidden. The document, its font and its box are read as it
     * builds (construct-only fields; @ref rebuild builds it again), the rest
     * every frame.
     */
    struct ALPHA_API ui_anchor_component
    {
        ui_anchor_component();
        ~ui_anchor_component();
        ui_anchor_component(ui_anchor_component&&) noexcept;
        ui_anchor_component& operator=(ui_anchor_component&&) noexcept;
        ui_anchor_component(const ui_anchor_component&) = delete;
        ui_anchor_component& operator=(const ui_anchor_component&) = delete;

        /** @brief An anchor with this one's settings, which builds its own widgets. */
        ui_anchor_component clone() const;

        /** @brief Builds the document's widgets under @p owner. */
        void on_attach(node& owner);

        /** @brief Destroys the widgets. Called before the component is freed. */
        void on_destroy();

        /** @brief Hides the document while @p active is false. */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Places the document for this frame through @p world's active
         *        camera. Called once per rendered frame by the render
         *        extraction, before the documents are restyled.
         */
        void update(node& owner, const rendering_engine::render_world& world);

        /** @brief Builds the widgets again from the settings as they are now. */
        void rebuild(node& owner);

        /** @brief The UI document, a @c .ui.json asset; empty for none. */
        std::string document;
        /** @brief The font of a label whose document gives none; empty for the engine's. */
        std::string font;
        /** @brief The box the document is laid out in, in points. */
        core::math::vec2 box{200.0f, 60.0f};
        /** @brief The point of the box that stands on the projected point, as fractions of the box from its top-left.
         */
        core::math::vec2 pivot{0.5f, 1.0f};
        /** @brief The point's offset from the node, in metres along the world's axes. */
        core::math::vec3 offset{0.0f, 0.0f, 2.0f};
        /** @brief How it scales with distance, hides and holds to the screen's edge. */
        ui_anchor_settings settings{};
        /** @brief What hides it behind something in the world. */
        ui_anchor_occlusion occlusion{ui_anchor_occlusion::none};
        /** @brief Its opacity while its point is hidden behind something. */
        float occluded_opacity{0.3f};
        /** @brief The seconds it takes to fade all the way in or out. */
        float fade_time{0.15f};

        /** @brief The widgets it built, by name; null before it is built. */
        const std::shared_ptr<ui_instance>& instance() const noexcept
        {
            return m_instance;
        }

        /** @brief Where it stood at the last update. */
        const ui_anchor_projection& projection() const noexcept
        {
            return m_projection;
        }

        /** @brief Whether a body hid its point at the last update. */
        bool occluded() const noexcept
        {
            return m_occluded;
        }

        /** @brief Its opacity at the last update, faded towards what it shows at. */
        float opacity() const noexcept
        {
            return m_opacity;
        }

        /** @brief The node its widgets are built under; null before it is built or without a document. */
        node* widgets_root() const noexcept
        {
            return m_root.get();
        }

        /**
         * @brief Places the document for a camera of @p view_projection whose
         *        eye is at @p eye, with its point at @p point (both in one
         *        space) and the screen @p drawable pixels large at
         *        @p ui_scale pixels per point, after @p seconds of real time,
         *        hidden behind something when @p occluded: the projection,
         *        the fade and the document's anchor target. The camera-free
         *        half of @ref update.
         */
        void place(const core::math::mat4& view_projection,
                   const core::math::vec3& eye,
                   const core::math::vec3& point,
                   const core::math::vec2& drawable,
                   float ui_scale,
                   float seconds,
                   bool occluded);

    private:
        void build(node& owner);
        void release();
        // Hands the document its anchor: hidden when @p shown is false.
        void hand_anchor(const core::math::vec2& point, float scale, bool shown, float ui_scale);

        std::shared_ptr<ui_instance> m_instance;
        node* m_owner{nullptr};
        node_handle m_root{};
        ui_anchor_projection m_projection{};
        float m_opacity{0.0f};
        bool m_occluded{false};
        bool m_active{true};
    };
} // namespace runtime
