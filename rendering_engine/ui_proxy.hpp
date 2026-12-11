// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_proxy.hpp
 * @brief The renderer's copy of one UI element: its quads, grouped by the
 *        texture they sample, and the material they draw with.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <core/math/vec4.hpp>
#include <core/pool.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/ui_clip.hpp>

namespace rendering_engine
{
    class render_texture;
    struct ui_canvas_tag;

    /** @brief Names a @ref ui_canvas in the @ref render_world that created it. */
    using ui_canvas_handle = core::pool_handle<ui_canvas_tag>;

    /**
     * @brief A target UI elements draw into in place of the screen: a world
     *        panel's render texture, which a material samples.
     *
     * The renderer draws the elements of each enabled canvas with a target,
     * in their paint order, into it at the head of the frame, before any
     * view, over @ref background, so the views that sample it see this
     * frame's image; it draws a canvas again only when one of its elements,
     * their set or the canvas changed since it last drew it.
     * Its elements are laid out in its pixels, as a screen's in the
     * drawable's; a backdrop is not drawn on a canvas.
     */
    struct ui_canvas
    {
        // Shared with its owner; none draws nothing.
        std::shared_ptr<render_texture> target;
        // The colour the target is cleared to, linear, with its alpha.
        core::math::vec4 background{0.0f, 0.0f, 0.0f, 0.0f};
        // Whether the renderer draws it; a disabled canvas keeps what it last drew.
        bool enabled{true};
    };

    /**
     * @brief One draw of a UI element: the quads that sample one texture,
     *        four @ref ui_vertex corners each (top-left, top-right,
     *        bottom-right, bottom-left), split along the 0-2 diagonal.
     */
    struct ui_quad_group
    {
        // The texture the quads sample; a resource, shared by reference.
        gpu::texture texture{};
        std::vector<ui_vertex> vertices;
    };

    /**
     * @brief What a UI element draws: its quad groups, drawn in order, the
     *        ui material they draw with and the rect they are clipped to.
     */
    struct ui_element_data
    {
        // Not owned; its owner (the renderer, for its built-in ui
        // material) keeps it alive while a proxy names it.
        ui_material* mat{nullptr};
        std::vector<ui_quad_group> groups;
        // The rect every group is clipped to, as a scissor; none draws
        // over the whole drawable.
        std::optional<ui_clip> clip;
        // The mask every group is cut to, beyond the scissor; none for no mask.
        std::optional<ui_mask> mask;
        // What lies behind the element, blurred and drawn before its groups; none for no backdrop.
        std::optional<ui_backdrop> backdrop;
        // The canvas the element draws into; invalid for the screen.
        ui_canvas_handle canvas{};
    };

    /**
     * @brief Everything the UI pass reads about one element, owned by a
     *        @ref render_world: a copy of the element's draw data and a
     *        stamp that advances with every write, so the renderer uploads
     *        the quads again only after a change.
     */
    struct ui_proxy
    {
        ui_element_data data;
        uint64_t revision{0};
    };
} // namespace rendering_engine
