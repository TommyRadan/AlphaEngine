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
 * - @c visibility, @c visible or @c hidden.
 *
 * @c color, @c font, @c font-size and @c visibility inherit from the
 * parent widget; the others start at their initial values. A colour is
 * @c #rgb, @c #rgba, @c #rrggbb, @c #rrggbbaa, @c rgb(r, g, b),
 * @c rgba(r, g, b, a) (channels 0 to 255, alpha 0 to 1) or one of the
 * names @c transparent, @c black, @c white, @c red, @c green, @c blue,
 * @c yellow, @c gray / @c grey; a length is a number with an optional
 * @c px unit.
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
        std::array<int, 3> specificity() const;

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
