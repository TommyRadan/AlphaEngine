// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file element.hpp
 * @brief Base of the 2D UI widgets a scene node draws on top of the frame.
 */

#pragma once

#include <cstdint>
#include <optional>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/mask.hpp>
#include <rendering_engine/ui_proxy.hpp>

namespace rendering_engine::ui
{
    /**
     * @brief Something the UI pass draws: quads grouped by texture, in the
     *        drawable's pixel space, optionally clipped to a rect and cut to a mask.
     *
     * An element holds what it draws on the CPU and answers @ref capture
     * with it. Whoever owns it (a @c runtime::ui_element_component) keeps a
     * UI proxy in a @ref render_world; the render extraction copies
     * @ref capture into that proxy whenever @ref revision moved, so a change
     * made to an element reaches the frame after it, and the renderer never
     * reads the element itself.
     *
     * A clip (@ref set_clip) keeps only the element's pixels inside a rect
     * of the drawable, as the UI pass's scissor: the viewport of a scroll
     * view, whose content elements all share its clip and move under it.
     */
    struct ALPHA_API element
    {
        virtual ~element() = default;

        element(const element&) = delete;
        element& operator=(const element&) = delete;

        /**
         * @brief What the element draws: its quad groups in paint order, the
         *        ui material they draw with and its clip. May first bring
         *        the quads up to date with the element's settings.
         */
        ui_element_data capture();

        /**
         * @brief Brings what the element draws up to date with what it
         *        depends on outside itself, advancing @ref revision when
         *        that changed: a label re-lays out its text when its font's
         *        fallback chain changed. The render extraction calls it
         *        before it compares revisions.
         */
        virtual void refresh() {}

        /**
         * @brief Clips the element to @p clip, a rect placed in the drawable
         *        like a top-level element (see @ref layout_rect::as_clip;
         *        its rotation is ignored). Pixels outside it are not drawn,
         *        and @ref clip_contains answers false for points there.
         */
        void set_clip(const layout_rect& clip);

        /** @brief Draws the element unclipped again. */
        void clear_clip();

        /**
         * @brief Cuts the element to @p mask beyond its clip
         *        (rendering_engine/ui/mask.hpp): its pixels outside the
         *        mask's rounded rect, or where its image is clear, are not
         *        drawn, and @ref clip_contains answers false for points
         *        there.
         */
        void set_mask(const element_mask& mask);

        /** @brief Draws the element unmasked again. */
        void clear_mask();

        /** @brief The mask the element is cut to, if any. */
        const std::optional<element_mask>& get_mask() const noexcept
        {
            return m_mask;
        }

        /** @brief Whether the element draws; a hidden one draws nothing and keeps its quads. */
        void set_visible(bool visible);
        bool is_visible() const noexcept
        {
            return m_visible;
        }

        /**
         * @brief Multiplies everything the element draws by @p opacity, in
         *        [0, 1], over what its own colours give: an anchored
         *        document's fade (runtime/components/ui_anchor_component.hpp).
         */
        void set_opacity(float opacity);
        float opacity() const noexcept
        {
            return m_opacity;
        }

        /** @brief The rect the element is clipped to, if any. */
        const std::optional<layout_rect>& get_clip() const noexcept
        {
            return m_clip;
        }

        /**
         * @brief Whether @p point (UI pixels) lies inside the element's clip
         *        and its mask resolved against @p drawable; always true
         *        while it has neither. A hit test of a clipped element checks this as well,
         *        so a widget scrolled out of its viewport takes no clicks.
         *        Edges follow @ref rect::contains.
         */
        bool clip_contains(const rect& drawable, const core::math::vec2& point) const;

        /**
         * @brief Advances whenever @ref capture would answer differently, so
         *        a proxy is rewritten only after a change. Never 0.
         */
        uint64_t revision() const noexcept
        {
            return m_revision;
        }

    protected:
        element() = default;

        /**
         * @brief The element's quad groups and material, for @ref capture,
         *        which adds the clip.
         */
        virtual ui_element_data capture_quads() = 0;

        // Advances @ref revision after a change to what the element draws.
        void changed() noexcept
        {
            ++m_revision;
        }

    private:
        uint64_t m_revision{1};
        std::optional<layout_rect> m_clip;
        std::optional<element_mask> m_mask;
        bool m_visible{true};
        float m_opacity{1.0f};
    };
} // namespace rendering_engine::ui
