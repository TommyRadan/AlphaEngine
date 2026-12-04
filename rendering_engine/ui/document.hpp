// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file document.hpp
 * @brief UI documents: a tree of widgets with anchors, layout and styles,
 *        saved as a @c .ui.json file the runtime builds widgets from and the
 *        editor's UI designer edits.
 *
 * A document is data only, with no device: @ref parse_document reads one,
 * @ref serialize_document writes one, and @ref place_document resolves the
 * tree into the top-level layout rects the widgets are drawn at, which is
 * what @c runtime::instantiate_ui builds panels and labels from and what the
 * designer's canvas draws.
 *
 * The file:
 * @code{.json}
 * {
 *     "format": "alphaengine.ui",
 *     "version": 1,
 *     "styles": { "button": { "color": "#141418a0", "font_size": 18 } },
 *     "widgets": [
 *         {
 *             "name": "quit_button",
 *             "type": "panel",
 *             "style": "button",
 *             "anchor": "bottom_right",
 *             "pivot": "bottom_right",
 *             "position": [-12, -12],
 *             "size": [56, 32],
 *             "children": [
 *                 { "name": "caption", "type": "label", "anchor": "center", "pivot": "center", "text": "Esc" }
 *             ]
 *         }
 *     ]
 * }
 * @endcode
 *
 * A widget is a @c group (a rect that only places its children), a
 * @c panel (a flat rectangle) or a @c label (text). Its rect is a
 * @ref layout_rect inside its parent's: @c anchor (a point: a name such as
 * @c "top_left" or @c [x, y] fractions), or @c anchor_min and @c anchor_max
 * (stretched with the parent between them), @c pivot, @c position, @c size
 * (pixels; 100 by 100 by default) and @c rotation (radians, the widget's
 * own: a child does not turn with its parent). A top-level widget's parent
 * is the drawable. A label is pinned to its anchor point (text does not
 * stretch) and sizes itself to its text; its @c size is what a layout
 * reserves for it and the box the designer shows.
 *
 * @c layout arranges a widget's children along one axis:
 * @c {"direction": "vertical" | "horizontal", "spacing": 8, "padding": 0}
 * puts each child @c padding pixels in from the parent's top (left) edge,
 * then @c spacing pixels after the previous child's @c size, its anchor,
 * pivot and position on that axis replaced; the other axis keeps the
 * child's own. @c "clip_children": true clips every widget below this one
 * to its rect (as a scroll view's viewport does), the innermost such
 * ancestor winning.
 *
 * Colours are @c "#rrggbb" or @c "#rrggbbaa". A @c style names an entry of
 * @c styles, whose @c color, @c font and @c font_size a widget takes where
 * it sets none of its own; a label's @c font is a font file's path (a font
 * asset's), empty for the font the instantiation is handed. A label's
 * @c text_key names its text in the game's string tables
 * (runtime/localization.hpp), shown in the current locale in place of
 * @c text, which stays what the designer shows.
 */

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/layout_rect.hpp>

namespace rendering_engine::ui
{
    /** @brief The format name a UI document file carries. */
    inline constexpr std::string_view document_format = "alphaengine.ui";

    /** @brief The version @ref serialize_document writes and @ref parse_document reads. */
    inline constexpr int document_version = 1;

    /** @brief What a widget draws. */
    enum class widget_kind
    {
        /** @brief Nothing: a rect that places its children. */
        group,
        /** @brief A flat rectangle (@ref panel). */
        panel,
        /** @brief Text (@ref label). */
        label,
    };

    /** @brief The axis a widget's @ref widget_layout arranges its children along. */
    enum class layout_direction
    {
        /** @brief No layout: each child is placed by its own rect. */
        none,
        vertical,
        horizontal,
    };

    /** @brief How a widget arranges its children (see the file comment). */
    struct widget_layout
    {
        layout_direction direction{layout_direction::none};
        /** @brief Pixels between one child's extent and the next child. */
        float spacing{0.0f};
        /** @brief Pixels from the parent's leading edge to the first child. */
        float padding{0.0f};

        bool operator==(const widget_layout&) const = default;
    };

    /** @brief A named set of defaults widgets refer to by @ref widget::style. */
    struct widget_style
    {
        std::optional<assets::color> color;
        std::optional<std::string> font;
        std::optional<float> font_size;
    };

    /** @brief One widget of a document, with its children in paint order. */
    struct widget
    {
        /** @brief What scripts and native code look the widget up by; unique in a document. */
        std::string name;
        widget_kind kind{widget_kind::panel};
        /** @brief The rect inside the parent's (a label uses @c anchor_min as its point). */
        layout_rect rect{layout_rect::anchored(anchor::top_left, anchor::top_left, {}, {100.0f, 100.0f})};
        /** @brief A key of @ref document::styles, or empty. */
        std::string style;
        std::optional<assets::color> color;
        /** @brief A label's text. */
        std::string text;
        /**
         * @brief The key of a label's text in the game's string tables; the
         *        instantiation shows that key's text in the current locale,
         *        in place of @ref text, and follows the locale. Empty for none.
         */
        std::string text_key;
        /** @brief A label's font file; unset takes the style's. */
        std::optional<std::string> font;
        /** @brief A label's pixel height; unset takes the style's, else 16. */
        std::optional<float> font_size;
        widget_layout layout;
        bool clip_children{false};
        std::vector<widget> children;
    };

    /** @brief A UI document: its styles and its top-level widgets in paint order. */
    struct document
    {
        std::map<std::string, widget_style> styles;
        std::vector<widget> widgets;
    };

    /**
     * @brief Reads a document from the JSON text @p text.
     * @return The document, or nothing with @p error saying what is wrong
     *         (an unknown key, a malformed value, a style that is not
     *         defined, a duplicated name).
     */
    ALPHA_API std::optional<document> parse_document(std::string_view text, std::string& error);

    /**
     * @brief Writes @p doc as JSON text @ref parse_document reads back to an
     *        equal document; a value at its default is left out.
     */
    ALPHA_API std::string serialize_document(const document& doc);

    /**
     * @brief The rect of @p child, placed inside @p parent (both relative to
     *        their own parents), as a rect relative to @p parent's parent:
     *        resolving the result against any rect gives what resolving
     *        @p child against @p parent resolved there gives. The result
     *        keeps @p child's rotation; @p parent's is ignored.
     */
    ALPHA_API layout_rect compose(const layout_rect& parent, const layout_rect& child);

    /** @brief A widget of a document as it is drawn, from @ref place_document. */
    struct placed_widget
    {
        /** @brief The widget, in the document handed to @ref place_document. */
        const widget* source{nullptr};
        /** @brief Index of the parent in the placed list, or @c npos for a top-level widget. */
        std::size_t parent{npos};
        /** @brief Indices from the top-level list down to the widget (see @ref widget_at). */
        std::vector<std::size_t> path;
        /** @brief The rect relative to the drawable. */
        layout_rect rect;
        /** @brief The rect, relative to the drawable, the widget is clipped to, if any. */
        std::optional<layout_rect> clip;
        /** @brief The colour, its style's applied (opaque white when neither sets one). */
        assets::color color{255, 255, 255, 255};
        /** @brief A label's font, its style's applied; empty for the instantiation's. */
        std::string font;
        /** @brief A label's pixel height, its style's applied. */
        float font_size{16.0f};

        static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    };

    /**
     * @brief Every widget of @p doc in paint order (depth first, a parent
     *        before its children) with its rect resolved to the drawable,
     *        its layout and clip applied and its style resolved. The
     *        entries point into @p doc, which must outlive them unchanged.
     */
    ALPHA_API std::vector<placed_widget> place_document(const document& doc);

    /** @brief The widget of @p doc named @p name, or @c nullptr. */
    ALPHA_API const widget* find_widget(const document& doc, std::string_view name);

    /** @brief The widget at @p path (indices from the top-level list down), or @c nullptr. */
    ALPHA_API widget* widget_at(document& doc, const std::vector<std::size_t>& path);

    /** @copydoc widget_at */
    ALPHA_API const widget* widget_at(const document& doc, const std::vector<std::size_t>& path);

    /** @brief The document's name for @p kind: @c "group", @c "panel" or @c "label". */
    ALPHA_API std::string_view kind_name(widget_kind kind);

    /** @brief Formats @p value as @c "#rrggbbaa". */
    ALPHA_API std::string color_to_hex(const assets::color& value);

    /** @brief Reads @c "#rrggbb" (opaque) or @c "#rrggbbaa"; nothing for anything else. */
    ALPHA_API std::optional<assets::color> color_from_hex(std::string_view text);
} // namespace rendering_engine::ui
