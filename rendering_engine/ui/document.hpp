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
 *     "version": 2,
 *     "styles": { "button": { "color": "#141418a0", "font_size": 18 } },
 *     "stylesheets": [ "ui/theme.uistyle" ],
 *     "rules": ".button:hover { border-width: 2px; border-color: var(--accent); }",
 *     "widgets": [
 *         {
 *             "name": "quit_button",
 *             "type": "panel",
 *             "style": "button",
 *             "classes": [ "primary" ],
 *             "inline_style": "border-radius: 6px",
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
 * @c panel (a flat rectangle), a @c label (text), or a @c button,
 * @c toggle, @c slider, @c progress_bar, @c image, @c scroll_view,
 * @c list_view, @c tab_view, @c dropdown, @c dialog or @c text_field,
 * which draw as panels and are built of parts
 * (rendering_engine/ui/widgets.hpp), with their @c value, @c min, @c max,
 * @c step, @c image and @c items, and a text field's @c text,
 * @c placeholder, @c max_length and @c password; a label's @c rich reads
 * its text as markup (rendering_engine/ui/rich_text.hpp). Any
 * widget may have a @c tooltip. Its rect is a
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
 * Colours are @c "#rrggbb" or @c "#rrggbbaa". A label's @c text_key names
 * its text in the game's string tables (runtime/localization.hpp), shown
 * in the current locale in place of @c text, which stays what the
 * designer shows.
 *
 * Widgets are styled by stylesheets (rendering_engine/ui/stylesheet.hpp),
 * whose selectors name a widget by its type (@c group, @c panel,
 * @c label), its @c name and its @c classes. The cascade of a document,
 * from the weakest: its named @c styles, each read as the class rules of
 * that name (@ref named_style_rules: a style's @c color is a panel's or a
 * group's @c background-color and a label's text @c color, its @c font
 * and @c font_size a label's), the files its @c stylesheets list (paths of
 * @c .uistyle assets, which @c runtime::instantiate_ui reads), its own
 * @c rules (stylesheet text), then a theme sheet the game swaps at run
 * time; a widget's @c inline_style (declarations, as an HTML @c style
 * attribute) and its own @c color, @c font and @c font_size win over all of
 * them. A widget's @c style names one of the named styles and adds it to
 * its classes. A widget's @c padding insets the rect its children are
 * placed in.
 *
 * Version 2 adds @c classes, @c inline_style, @c stylesheets and @c rules;
 * @ref parse_document reads version 1 as well, a version 1 document being
 * a version 2 one without them, and @ref serialize_document writes
 * version 2.
 */

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/flex_layout.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/ui_animation.hpp>

namespace rendering_engine::ui
{
    /** @brief The format name a UI document file carries. */
    inline constexpr std::string_view document_format = "alphaengine.ui";

    /** @brief The version @ref serialize_document writes; @ref parse_document reads it and every earlier one. */
    inline constexpr int document_version = 2;

    /** @brief What a widget draws. */
    enum class widget_kind
    {
        /** @brief Nothing: a rect that places its children. */
        group,
        /** @brief A flat rectangle (@ref panel). */
        panel,
        /** @brief Text (@ref label). */
        label,
        /** @brief A panel clicked by the pointer or from code, with a @c text part (rendering_engine/ui/widgets.hpp).
         */
        button,
        /** @brief A checkbox or switch: a @c box part holding a @c check part, and a @c text part. */
        toggle,
        /** @brief A value between @c min and @c max in @c step steps: a @c track holding a @c fill and a @c thumb. */
        slider,
        /** @brief A value from 0 to 1 shown as a @c fill part. */
        progress_bar,
        /** @brief A texture asset (@c image), drawn at its aspect. */
        image,
        /** @brief Its children in a @c content part scrolled inside a clipped @c viewport, with a scroll bar. */
        scroll_view,
        /** @brief @c items rows made from its first child, as many as show, recycled as it scrolls. */
        list_view,
        /** @brief Its children as pages, the one its @c value selects shown, with a tab button each. */
        tab_view,
        /** @brief A button showing the option its @c value selects, opening a list of its children as options. */
        dropdown,
        /** @brief A modal box of its children over a scrim it fills, shown while its @c value is 1. */
        dialog,
        /** @brief One line of editable @c text, with a caret, a selection and a @c placeholder shown while empty. */
        text_field,
        /**
         * @brief A shape its style names (rendering_engine/ui/shape.hpp), drawn as a panel; its @c value, 0 to 1,
         *        is the share of an arc's sweep it draws: a progress ring.
         */
        shape,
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

    /**
     * @brief A named set of defaults widgets refer to by @ref widget::style:
     *        the class rules of its name (see @ref named_style_rules).
     */
    struct widget_style
    {
        std::optional<assets::color> color;
        std::optional<std::string> font;
        std::optional<float> font_size;
    };

    /**
     * @brief One property of a widget bound to a path of its document's view
     *        model (runtime/ui_binding.hpp), written in a document as
     *        @c "bind": {"text": "player.name"} or, with options,
     *        @c "bind": {"value": {"path": "settings.volume", "mode": "two_way"}}.
     *
     * The property is @c text (a label's, or a button's, toggle's or text
     * field's), @c value (a toggle's, slider's, progress bar's, tab view's or
     * dropdown's), @c visible, @c disabled or @c class (a class added while
     * the path is true, named by @ref class_name), or @c items: a list
     * view's items, or a group's, panel's or scroll view's rows, one per
     * element of the collection at the path, built from the widget's first
     * child (its template) and kept by the element's field @ref key, so an
     * insert, a removal or a move keeps the other rows and their state.
     * Inside a row, a binding's path is relative to the row's element; one
     * starting with @c / is the root model's.
     */
    struct widget_binding
    {
        std::string property;
        /** @brief The view model's field, by name, nested objects' with dots (@c "player.name"). */
        std::string path;
        /** @brief Whether the widget writes back: a slider moved, a toggle clicked, a text field typed in. */
        bool two_way{false};
        /**
         * @brief Text made of the value, @c {} standing for it (@c "{:.0f}%"
         *        with a printf-like precision); empty for the value as it is.
         */
        std::string format;
        /** @brief Whether the value is a key of the game's string tables, shown in the current locale. */
        bool text_key{false};
        /** @brief The class a @c class binding adds while its value is true. */
        std::string class_name;
        /** @brief Whether the value turned false shows (a @c visible binding of a flag that hides). */
        bool invert{false};
        /** @brief An @c items binding's field of each element that names its row; empty to key rows by position. */
        std::string key;

        bool operator==(const widget_binding&) const = default;
    };

    /** @brief One widget of a document, with its children in paint order. */
    struct widget
    {
        /** @brief What scripts and native code look the widget up by; unique in a document. */
        std::string name;
        widget_kind kind{widget_kind::panel};
        /** @brief The rect inside the parent's (a label uses @c anchor_min as its point). */
        layout_rect rect{layout_rect::anchored(anchor::top_left, anchor::top_left, {}, {100.0f, 100.0f})};
        /** @brief A key of @ref document::styles, or empty; also one of the widget's classes. */
        std::string style;
        /** @brief The classes stylesheet selectors match (@c .name). */
        std::vector<std::string> classes;
        /** @brief Declarations that win over every rule, as an HTML @c style attribute's. */
        std::vector<declaration> inline_style;
        std::optional<assets::color> color;
        /** @brief A label's text, a button's or a toggle's caption, or a text field's text. */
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
        /** @brief A toggle's (0 or 1), a slider's or a progress bar's value. */
        std::optional<float> value;
        /** @brief A slider's least and greatest value and its step (0 or unset: none). */
        std::optional<float> min;
        std::optional<float> max;
        std::optional<float> step;
        /** @brief An image's texture, a path; empty for none. */
        std::string image;
        /** @brief A list view's number of items. */
        std::optional<int> items;
        /** @brief Text shown beside the widget while the pointer rests on it; empty for none. */
        std::string tooltip;
        /** @brief A text field's text shown while it is empty; empty for none. */
        std::string placeholder;
        /**
         * @brief What a screen reader calls the widget (runtime/ui_accessibility.hpp), in place of its text; empty
         *        for its text.
         */
        std::string accessible_name;
        /** @brief What a screen reader says of the widget besides its name; empty for its tooltip, if any. */
        std::string accessible_description;
        /** @brief The most characters (codepoints) a text field takes; unset for no limit. */
        std::optional<int> max_length;
        /** @brief Whether a text field shows its text as @c '*'s. */
        bool password{false};
        /** @brief Whether a label's text is markup (rendering_engine/ui/rich_text.hpp): colour, bold, italic, size,
         * icons. */
        bool rich{false};
        /** @brief The widget's properties bound to its document's view model (runtime/ui_binding.hpp), in order. */
        std::vector<widget_binding> bindings;
        std::vector<widget> children;
    };

    /** @brief A UI document: its styles and its top-level widgets in paint order. */
    struct document
    {
        std::map<std::string, widget_style> styles;
        /** @brief Paths of the stylesheet assets it is styled by, in cascade order. */
        std::vector<std::string> stylesheets;
        /** @brief Its own rules, after its stylesheets in the cascade. */
        stylesheet rules;
        std::vector<widget> widgets;
        /** @brief Its keyframed animations, by name (rendering_engine/ui/ui_animation.hpp). */
        std::vector<ui_animation> animations;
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

    /**
     * @brief A mask a widget cuts itself and its subtree to (rendering_engine/ui/mask.hpp): its rect, relative to
     *        the drawable, with corners of @ref radius, and the image whose alpha it takes (empty for none).
     */
    struct placed_mask
    {
        layout_rect rect;
        float radius{0.0f};
        std::string image;

        bool operator==(const placed_mask&) const = default;
    };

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
        /**
         * @brief The mask the widget is cut to beyond its clip, if any: its own, where its style asks for one
         *        (@c mask: shape, @c mask-image), else its nearest masked ancestor's.
         */
        std::optional<placed_mask> mask;
        /** @brief The colour, its style's applied (opaque white when neither sets one). */
        assets::color color{255, 255, 255, 255};
        /** @brief A label's font, its style's applied; empty for the instantiation's. */
        std::string font;
        /** @brief A label's pixel height, its style's applied. */
        float font_size{16.0f};
        /** @brief Every property of the widget's style, its cascade resolved. */
        computed_style style;
        /**
         * @brief Whether its parent's flex or grid layout placed it: its rect
         *        is the box the layout gave it, pinned to the parent's
         *        top-left corner, rather than its own.
         */
        bool in_flow{false};

        static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    };

    /**
     * @brief Every widget of @p doc in paint order (depth first, a parent
     *        before its children) with its rect resolved to the drawable,
     *        its layout and clip applied and its style resolved through
     *        the document's named styles and rules. The entries point into
     *        @p doc, which must outlive them unchanged.
     */
    ALPHA_API std::vector<placed_widget> place_document(const document& doc);

    /**
     * @brief @ref place_document with @p styles, one per widget in paint
     *        order (as @ref style_document gives them), in place of the
     *        document's own cascade.
     */
    ALPHA_API std::vector<placed_widget> place_document(const document& doc, std::span<const computed_style> styles);

    /** @brief What a document is laid out against besides its styles. */
    struct layout_context
    {
        /** @brief The drawable, in pixels; zero lays out against 1280 by 720. */
        core::math::vec2 drawable{0.0f, 0.0f};
        /** @brief Pixels per UI point: the display's scale times the game's @c ui.scale. */
        float scale{1.0f};
        /** @brief The pixels of each edge of the drawable outside the display's safe area. */
        box_sides safe_area;
        /** @brief Points a @c safe-area widget keeps from the safe area's edges besides. */
        float safe_area_margin{0.0f};
        /** @brief Each widget's content size, by its paint-order index; empty: each in flow takes its rect's size. */
        layout_measure measure;
    };

    /**
     * @brief @ref place_document with @p styles, laid out against
     *        @p context: the flex and grid containers lay out their
     *        children (rendering_engine/ui/flex_layout.hpp) at the size the
     *        drawable gives them, a widget whose style sets a @c width or
     *        @c height takes it on each axis its anchors pin, a
     *        @c safe-area widget is placed in its parent inset by the safe
     *        area, and every rect, its document's sizes and positions being
     *        points, is scaled to pixels by @c context.scale. Without a
     *        container, a scale of 1 and no @c safe-area widget, the rects
     *        are what they are without a context, and as affine in the
     *        drawable's size; a container's children are placed for
     *        @c context.drawable, and are laid out again when it changes.
     */
    ALPHA_API std::vector<placed_widget>
    place_document(const document& doc, std::span<const computed_style> styles, const layout_context& context);

    /** @brief Every widget of @p doc in paint order (as @ref place_document lists them). */
    ALPHA_API std::vector<const widget*> document_widgets(const document& doc);

    /** @brief The named styles of @p doc as the class rules they stand for (see the file comment). */
    ALPHA_API stylesheet named_style_rules(const document& doc);

    /**
     * @brief The classes of @p entry: its @ref widget::classes, then its
     *        named style's name when it has one.
     */
    ALPHA_API std::vector<std::string> widget_classes(const widget& entry);

    /**
     * @brief The declarations of @p entry that win over every rule: its own
     *        @c color, @c font and @c font_size, then its @c inline_style.
     */
    ALPHA_API std::vector<declaration> inline_declarations(const widget& entry);

    /** @brief What @ref style_document styles a document with besides its own named styles and rules. */
    struct document_style_sources
    {
        /** @brief The document's @ref document::stylesheets as loaded, in order (null for one that did not load). */
        std::span<const stylesheet* const> stylesheets;
        /** @brief The theme sheet, last in the cascade; null for none. */
        const stylesheet* theme{nullptr};
        /** @brief Each widget's classes in paint order, in place of @ref widget_classes; empty for those. */
        std::span<const std::vector<std::string>> classes;
        /** @brief Each widget's states in paint order; empty for none. */
        std::span<const state_flags> states;
    };

    /**
     * @brief The computed style of every widget of @p doc in paint order:
     *        its named styles, @p sources' stylesheets, its rules and
     *        @p sources' theme cascaded, with each widget's inline
     *        declarations on top.
     */
    ALPHA_API std::vector<computed_style> style_document(const document& doc,
                                                         const document_style_sources& sources = {});

    /** @brief The widget of @p doc named @p name, or @c nullptr. */
    ALPHA_API const widget* find_widget(const document& doc, std::string_view name);

    /** @copydoc find_widget */
    ALPHA_API widget* find_widget(document& doc, std::string_view name);

    /** @brief The widget at @p path (indices from the top-level list down), or @c nullptr. */
    ALPHA_API widget* widget_at(document& doc, const std::vector<std::size_t>& path);

    /** @copydoc widget_at */
    ALPHA_API const widget* widget_at(const document& doc, const std::vector<std::size_t>& path);

    /** @brief The document's name for @p kind (@c "group", @c "panel", @c "label"), the type selectors match. */
    ALPHA_API std::string_view kind_name(widget_kind kind);

    /** @brief The kind @ref kind_name names @p name, or nothing. */
    ALPHA_API std::optional<widget_kind> kind_from_name(std::string_view name);

    /** @brief Formats @p value as @c "#rrggbbaa". */
    ALPHA_API std::string color_to_hex(const assets::color& value);

    /** @brief Reads @c "#rrggbb" (opaque) or @c "#rrggbbaa"; nothing for anything else. */
    ALPHA_API std::optional<assets::color> color_from_hex(std::string_view text);
} // namespace rendering_engine::ui
