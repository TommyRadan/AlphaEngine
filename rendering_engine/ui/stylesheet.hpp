// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file stylesheet.hpp
 * @brief UI stylesheets: a CSS subset of selectors, states and variables
 *        that gives each widget of a UI document its look.
 *
 * A stylesheet (a @c .uistyle file, importer @c ui_style) is a list of
 * rules, each a comma-separated list of selectors and a block of
 * declarations:
 * @code{.css}
 * :root { --accent: #3080ff; --radius: 6px; }
 * button, panel.primary { background-color: var(--accent); border-radius: var(--radius); }
 * panel.primary:hover { opacity: 0.8; }
 * #quit_button label { color: white; font-size: 18px; }
 * @endcode
 *
 * A selector is one or more compound selectors joined by descendant
 * (whitespace) or child (@c >) combinators. A compound names a widget's
 * type (@c panel, @c label, @c group, or @c * for any), its classes
 * (@c .primary), its name (@c #quit_button) and the states it is in
 * (@c :hover, @c :pressed, @c :focus, @c :disabled, @c :selected), each
 * optional. Among the declarations that set a property of a widget, the
 * one of the selector of highest specificity wins (names, then classes
 * and states, then types), and among equals the one that comes last
 * (sheets in their cascade order, rules in their order in a sheet); a
 * widget's inline declarations win over every rule. C-style comments
 * may appear between tokens.
 *
 * Variables are custom properties declared in a @c :root rule
 * (@c --accent: #3080ff) and read with @c var(--accent) or
 * @c var(--accent, fallback) in any value. The variables of every sheet
 * of a cascade are merged in its order, so a theme sheet that comes last
 * (@c runtime::ui_document_component::set_theme) redefines them.
 *
 * The properties (see @ref computed_style):
 * - @c background-color, a colour (a panel's fill; opaque white when unset);
 * - @c background-image, @c url(path) of a texture, or @c none;
 * - @c background-slice, the image's 9-slice borders in pixels of both the
 *   image and the widget (one to four lengths, top right bottom left);
 * - @c background-tint, the colour the image is multiplied by;
 * - @c border-width and @c border-color (the text colour when unset);
 * - @c border-radius, the corners' radius in pixels;
 * - @c padding, one to four lengths, insetting the rect the widget's
 *   children are placed in;
 * - @c opacity, 0 to 1, multiplied down the subtree;
 * - @c color, the text colour; @c font (or @c font-family), a font file's
 *   path; @c font-size, the text's pixel height;
 * - a rich label's (rendering_engine/ui/rich_text.hpp) @c font-bold,
 *   @c font-italic and @c font-bold-italic, the font files of its bold,
 *   italic and bold italic text, and @c icon-atlas, the icon atlas its
 *   icons come from;
 * - @c nav-up, @c nav-down, @c nav-left and @c nav-right, a widget's name
 *   as @c #name: where the focus moves that way from this widget
 *   (runtime/ui_pointer.hpp), in place of the nearest widget that way;
 * - @c text-overflow, @c clip or @c ellipsis (a label's line too long for
 *   its box ends in an ellipsis);
 * - @c visibility, @c visible or @c hidden;
 * - layout (rendering_engine/ui/flex_layout.hpp): @c display (@c block, a
 *   widget placed by its own rect, @c flex or @c grid, a container laying
 *   out its children), @c flex-direction, @c flex-wrap, @c justify-content,
 *   @c align-items, @c align-self, @c align-content, @c flex-grow,
 *   @c flex-shrink, @c flex-basis, @c gap (one or two lengths: rows, then
 *   columns), @c row-gap, @c column-gap, @c margin, @c width, @c height,
 *   @c min-width, @c min-height, @c max-width, @c max-height,
 *   @c position (@c relative or @c absolute), @c left, @c top, @c right,
 *   @c bottom, @c aspect-ratio (a number, or @c w / @c h), the grid's
 *   @c grid-columns (a count) and @c grid-min-column-width (as many
 *   columns as fit cells that wide), @c safe-area (@c true insets the
 *   widget by the display's safe area) and @c white-space (@c normal wraps
 *   a label's text to its width, @c nowrap does not).
 *
 * @c color, @c font, @c font-size, @c font-bold, @c font-italic,
 * @c font-bold-italic, @c icon-atlas and @c visibility inherit from the
 * parent widget; the others start at their initial values. A colour is
 * @c #rgb, @c #rgba, @c #rrggbb, @c #rrggbbaa, @c rgb(r, g, b),
 * @c rgba(r, g, b, a) (channels 0 to 255, alpha 0 to 1) or one of the
 * names @c transparent, @c black, @c white, @c red, @c green, @c blue,
 * @c yellow, @c gray / @c grey; a length is a number with an optional
 * @c px unit, and a layout size may also be a percentage of the parent's
 * (@c 50%) or @c auto. Every length is in UI points, which the UI's scale
 * turns into pixels.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/easing.hpp>
#include <core/math/vec2.hpp>

namespace rendering_engine::ui
{
    /** @brief The states a widget can be in, as bits of a @ref state_flags. */
    namespace widget_state
    {
        inline constexpr std::uint32_t hover = 1u << 0u;
        inline constexpr std::uint32_t pressed = 1u << 1u;
        inline constexpr std::uint32_t focus = 1u << 2u;
        inline constexpr std::uint32_t disabled = 1u << 3u;
        inline constexpr std::uint32_t selected = 1u << 4u;
    } // namespace widget_state

    /** @brief A set of @ref widget_state bits. */
    using state_flags = std::uint32_t;

    /** @brief The state a stylesheet names @p name (@c "hover", ...), or nothing. */
    ALPHA_API std::optional<state_flags> state_from_name(std::string_view name);

    /** @brief One compound selector: a type, a name, classes and states, each optional. */
    struct compound_selector
    {
        /** @brief The widget type, empty for any. */
        std::string type;
        /** @brief The widget's name, empty for any. */
        std::string name;
        std::vector<std::string> classes;
        state_flags states{0};
        /** @brief Whether it is joined to the compound before it as a child (@c >) rather than a descendant. */
        bool child_of_previous{false};

        bool operator==(const compound_selector&) const = default;
    };

    /** @brief A selector: compounds from the outermost ancestor to the widget it styles. */
    struct selector
    {
        std::vector<compound_selector> compounds;

        /** @brief Names, then classes and states, then types: compared in that order. */
        ALPHA_API std::array<int, 3> specificity() const;

        bool operator==(const selector&) const = default;
    };

    /** @brief A property and its value as written (variables unresolved). */
    struct declaration
    {
        std::string property;
        std::string value;

        bool operator==(const declaration&) const = default;
    };

    /** @brief A rule: the selectors it applies to and its declarations. */
    struct style_rule
    {
        std::vector<selector> selectors;
        std::vector<declaration> declarations;

        bool operator==(const style_rule&) const = default;
    };

    /** @brief A parsed stylesheet: its rules and its @c :root variables, in order. */
    struct stylesheet
    {
        std::vector<style_rule> rules;
        /** @brief The variables its @c :root rules declare, by name with the leading @c --. */
        std::map<std::string, std::string> variables;

        bool empty() const
        {
            return rules.empty() && variables.empty();
        }

        bool operator==(const stylesheet&) const = default;
    };

    /**
     * @brief Reads a stylesheet from @p text.
     * @return The stylesheet, or nothing with @p error saying where and why
     *         (a malformed selector, an unknown property or state, a value
     *         its property does not take).
     */
    ALPHA_API std::optional<stylesheet> parse_stylesheet(std::string_view text, std::string& error);

    /**
     * @brief Reads a block of declarations, @c "border-radius: 4px; color: red",
     *        as an inline style is written.
     */
    ALPHA_API std::optional<std::vector<declaration>> parse_declarations(std::string_view text, std::string& error);

    /** @brief Writes @p sheet as text @ref parse_stylesheet reads back to an equal sheet. */
    ALPHA_API std::string serialize_stylesheet(const stylesheet& sheet);

    /** @brief Writes @p declarations as @c "a: b; c: d", as @ref parse_declarations reads them. */
    ALPHA_API std::string serialize_declarations(const std::vector<declaration>& declarations);

    /** @brief A colour as a stylesheet writes it (see the file comment); nothing for text that is none. */
    ALPHA_API std::optional<assets::color> parse_style_color(std::string_view text);

    /** @brief Whether @p property is one a stylesheet may set (see the file comment). */
    ALPHA_API bool is_style_property(std::string_view property);

    /** @brief The four sides of a box, in pixels. */
    struct box_sides
    {
        float top{0.0f};
        float right{0.0f};
        float bottom{0.0f};
        float left{0.0f};

        bool operator==(const box_sides&) const = default;
    };

    /**
     * @brief One property's transition (@c transition: opacity 0.2s
     *        ease-out 0.1s): how long a change of it takes, along which
     *        curve, after how long a delay.
     *
     * The property is one a transition animates (@ref transitioned_properties),
     * @c transform for @c translate, @c scale and @c rotate together, or
     * @c all for every one.
     */
    struct style_transition
    {
        std::string property;
        /** @brief Seconds. */
        float duration{0.0f};
        /** @brief Seconds before it starts. */
        float delay{0.0f};
        core::math::easing curve{core::math::easing::out_cubic};

        bool operator==(const style_transition&) const = default;
    };

    /**
     * @brief The properties a transition animates: @c opacity, @c color,
     *        @c background-color, @c background-tint, @c border-color,
     *        @c border-width, @c border-radius, @c padding, @c width,
     *        @c height, @c translate, @c scale and @c rotate.
     */
    ALPHA_API std::span<const std::string_view> transitioned_properties();

    /** @brief One colour stop of a gradient, at its place along the gradient from 0 to 1. */
    struct gradient_stop
    {
        assets::color color{0, 0, 0, 255};
        float position{0.0f};

        bool operator==(const gradient_stop& other) const
        {
            return color.r == other.color.r && color.g == other.color.g && color.b == other.color.b &&
                   color.a == other.color.a && position == other.position;
        }
    };

    /**
     * @brief A linear or radial gradient, as a stylesheet writes one
     *        (@c linear-gradient(...), @c radial-gradient(...);
     *        rendering_engine/ui/gradient.hpp samples it).
     *
     * A linear gradient runs across the widget's box at @ref angle (CSS's:
     * 0 towards the top, a quarter turn towards the right), over the length
     * that takes its first and last stop to the box's far corners; a radial
     * one runs out from @ref center (fractions of the box) to its farthest
     * corner, as a circle or an ellipse of the box's proportions. The stops
     * are in order, their positions from 0 to 1 and never decreasing.
     */
    struct style_gradient
    {
        enum class shape : std::uint8_t
        {
            linear,
            radial,
        };

        shape kind{shape::linear};
        /** @brief A linear gradient's direction, in radians clockwise from up. */
        float angle{3.14159265358979f};
        /** @brief Whether a radial gradient is a circle rather than an ellipse. */
        bool circle{false};
        float center_x{0.5f};
        float center_y{0.5f};
        std::vector<gradient_stop> stops;

        bool operator==(const style_gradient&) const = default;
    };

    /**
     * @brief One shadow of a @c box-shadow or @c text-shadow list:
     *        @c [inset] <x> <y> [<blur> [<spread>]] [<color>], as CSS reads it.
     *
     * The offset moves the shadow right and down, in points; the blur is the
     * CSS blur radius, twice the standard deviation of the Gaussian the shape
     * is blurred by; the spread grows the shape (shrinks it, negative) before
     * the blur. An inset shadow falls inside the box, cast by its edges.
     * A text shadow has no spread and is never inset.
     */
    struct style_shadow
    {
        float offset_x{0.0f};
        float offset_y{0.0f};
        float blur{0.0f};
        float spread{0.0f};
        assets::color color{0, 0, 0, 255};
        bool inset{false};

        bool operator==(const style_shadow& other) const
        {
            return offset_x == other.offset_x && offset_y == other.offset_y && blur == other.blur &&
                   spread == other.spread && color.r == other.color.r && color.g == other.color.g &&
                   color.b == other.color.b && color.a == other.color.a && inset == other.inset;
        }
    };

    /**
     * @brief The shape a panel draws in place of its box (rendering_engine/ui/shape.hpp):
     *        a style's @c shape, @c shape-points, @c arc-start, @c arc-sweep,
     *        @c shape-value and @c stroke-linecap. It is filled with the
     *        background colour and stroked with the border's colour and width.
     */
    struct style_shape
    {
        enum class shape_kind : std::uint8_t
        {
            /** @brief No shape: the panel draws its box. */
            none,
            rect,
            ellipse,
            /** @brief Part of the ellipse the box holds, from @ref arc_start through @ref arc_sweep times @ref value.
             */
            arc,
            /** @brief An open line through @ref points. */
            line,
            /** @brief A closed polygon through @ref points. */
            polygon,
        };

        /** @brief How the ends of an open stroke are cut. */
        enum class line_cap : std::uint8_t
        {
            butt,
            round,
            square,
        };

        shape_kind kind{shape_kind::none};
        /** @brief A line's or polygon's points, as fractions of the box, (0, 0) its top-left corner. */
        std::vector<core::math::vec2> points;
        /** @brief Where an arc starts, in radians clockwise from up. */
        float arc_start{0.0f};
        /** @brief How far a whole arc turns, in radians clockwise (negative: anticlockwise). */
        float arc_sweep{6.28318530717959f};
        /** @brief The share of the sweep the arc draws, 0 to 1: a progress ring's value. */
        float value{1.0f};
        line_cap cap{line_cap::butt};

        bool operator==(const style_shape&) const = default;
    };

    /** @brief A layout length: unset, @c auto, points or a percentage of the parent's. */
    struct style_length
    {
        enum class unit : std::uint8_t
        {
            unset,
            automatic,
            points,
            percent,
        };

        unit kind{unit::unset};
        float value{0.0f};

        bool operator==(const style_length&) const = default;

        static style_length points(float value)
        {
            return style_length{unit::points, value};
        }
        static style_length percent(float value)
        {
            return style_length{unit::percent, value};
        }
        static style_length automatic()
        {
            return style_length{unit::automatic, 0.0f};
        }
    };

    /** @brief How a widget places its children. */
    enum class display_mode : std::uint8_t
    {
        /** @brief Each child by its own rect. */
        block,
        /** @brief A flexbox container. */
        flex,
        /** @brief A grid of equal columns. */
        grid,
    };

    enum class flex_direction : std::uint8_t
    {
        row,
        row_reverse,
        column,
        column_reverse,
    };

    enum class flex_wrap : std::uint8_t
    {
        no_wrap,
        wrap,
        wrap_reverse,
    };

    /** @brief A flexbox alignment: @c justify-content's and @c align-*'s values. */
    enum class flex_align : std::uint8_t
    {
        automatic,
        flex_start,
        center,
        flex_end,
        stretch,
        baseline,
        space_between,
        space_around,
        space_evenly,
    };

    enum class position_mode : std::uint8_t
    {
        relative,
        absolute,
    };

    /** @brief A widget's style, every property resolved. */
    struct computed_style
    {
        /** @brief The fill; unset fills a panel opaque white. */
        std::optional<assets::color> background_color;
        /** @brief A texture's path; empty for none. */
        std::string background_image;
        box_sides background_slice;
        assets::color background_tint{255, 255, 255, 255};
        float border_width{0.0f};
        /** @brief The border's colour; unset takes @ref color. */
        std::optional<assets::color> border_color;
        float border_radius{0.0f};
        box_sides padding;
        /** @brief The widget's own opacity. */
        float opacity{1.0f};
        /** @brief The opacity it is drawn with: its own times every ancestor's. */
        float effective_opacity{1.0f};
        /** @brief The text colour. */
        assets::color color{255, 255, 255, 255};
        /** @brief A font file's path; empty for the instantiation's font. */
        std::string font;
        float font_size{16.0f};
        bool visible{true};

        display_mode display{display_mode::block};
        flex_direction direction{flex_direction::row};
        flex_wrap wrap{flex_wrap::no_wrap};
        flex_align justify_content{flex_align::flex_start};
        flex_align align_items{flex_align::stretch};
        flex_align align_self{flex_align::automatic};
        flex_align align_content{flex_align::stretch};
        float grow{0.0f};
        float shrink{1.0f};
        style_length basis{style_length::automatic()};
        float row_gap{0.0f};
        float column_gap{0.0f};
        box_sides margin;
        style_length width;
        style_length height;
        style_length min_width;
        style_length min_height;
        style_length max_width;
        style_length max_height;
        position_mode position{position_mode::relative};
        style_length left;
        style_length top;
        style_length right;
        style_length bottom;
        /** @brief Width over height; 0 for none. */
        float aspect_ratio{0.0f};
        /** @brief A grid's column count; 0 fits as many as @ref grid_min_column_width allows. */
        int grid_columns{0};
        float grid_min_column_width{0.0f};
        /** @brief Whether the widget is inset by the display's safe area. */
        bool safe_area{false};
        /** @brief Whether a label's text wraps to the width it is laid out at. */
        bool text_wrap{true};
        /** @brief Whether a label's line too long for its box ends in an ellipsis (@c text-overflow: ellipsis). */
        bool text_ellipsis{false};
        /**
         * @brief The font files of a rich label's bold, italic and bold
         *        italic text; empty draws the font's own, thickened or
         *        slanted.
         */
        std::string font_bold;
        std::string font_italic;
        std::string font_bold_italic;
        /**
         * @brief The widgets the focus moves to by direction from this one
         *        (@c nav-up: #quit), by name; empty for the nearest that way.
         */
        std::string nav_up;
        std::string nav_down;
        std::string nav_left;
        std::string nav_right;
        /** @brief The icon atlas a rich label's icons come from (@c .icons.json, assets/icon_atlas.hpp); empty for
         * none. */
        std::string icon_atlas;

        /**
         * @brief The widget transform, outside layout (@c translate: 10px 0,
         *        @c scale: 1.2, @c rotate: 15deg): its rect moved by the
         *        translation, in points, and scaled and turned about its pivot,
         *        its children with it; the layout places every widget as if
         *        it had none.
         */
        float translate_x{0.0f};
        float translate_y{0.0f};
        float scale_x{1.0f};
        float scale_y{1.0f};
        /** @brief Radians, clockwise on the screen. */
        float rotate{0.0f};
        /** @brief The gradient a panel fills with (@c background-image: linear-gradient(...)) in place of an image. */
        std::optional<style_gradient> background_gradient;
        /** @brief The gradient its border is drawn in (@c border-image), in place of its border colour. */
        std::optional<style_gradient> border_gradient;
        /** @brief The gradient a label's text is drawn in (@c text-gradient), in place of its colour. */
        std::optional<style_gradient> text_gradient;
        /** @brief The deviation, in points, of the blur of what lies behind a panel (@c backdrop-filter: blur(...)). */
        float backdrop_blur{0.0f};
        /** @brief Whether the widget cuts itself and its subtree to its rounded shape (@c mask: shape). */
        bool mask{false};
        /** @brief The image whose alpha the widget cuts itself and its subtree to (@c mask-image: url(...)). */
        std::string mask_image;
        /** @brief The shape a panel draws in place of its box. */
        style_shape shape;
        /** @brief The shadows a panel casts (@c box-shadow), drawn in list order, the first on top. */
        std::vector<style_shadow> box_shadows;
        /** @brief The shadows a label's text casts (@c text-shadow), inherited, the first on top. */
        std::vector<style_shadow> text_shadows;
        /** @brief The width of the outline around a label's glyphs (@c text-outline), inherited; 0 for none. */
        float text_outline_width{0.0f};
        /** @brief The outline's colour. */
        assets::color text_outline_color{0, 0, 0, 255};
        /** @brief The transitions of its properties (@c transition), each property's last one winning. */
        std::vector<style_transition> transitions;
    };

    /** @brief Whether @p a and @p b set every property alike. */
    ALPHA_API bool operator==(const computed_style& a, const computed_style& b);

    /**
     * @brief One widget as the cascade sees it, in a list where a parent
     *        comes before its children.
     */
    struct style_node
    {
        std::string_view type;
        std::string_view name;
        std::span<const std::string> classes;
        state_flags states{0};
        /** @brief Declarations that win over every rule (an inline style). */
        std::span<const declaration> inline_declarations;
        /** @brief Index of the parent in the list, or @c npos. */
        std::size_t parent{npos};

        static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    };

    /** @brief Whether @p sel matches @p nodes[@p index], its ancestors found through their parents. */
    ALPHA_API bool matches(const selector& sel, std::span<const style_node> nodes, std::size_t index);

    /**
     * @brief The computed style of every node of @p nodes (parents before
     *        children), cascading @p sheets in order: later sheets win
     *        among equal specificity, and their variables replace earlier
     *        ones. A value that does not resolve (an undefined variable, a
     *        malformed value behind one) leaves its property as the next
     *        declaration down the cascade has it.
     */
    ALPHA_API std::vector<computed_style> compute_styles(std::span<const style_node> nodes,
                                                         std::span<const stylesheet* const> sheets);
} // namespace rendering_engine::ui
