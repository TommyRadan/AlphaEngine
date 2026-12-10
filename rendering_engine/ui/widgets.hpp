// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file widgets.hpp
 * @brief The widget kinds of a UI document beyond groups, panels and
 *        labels: what they are made of, how their values step and fill,
 *        and the look they have before a stylesheet gives them another.
 *
 * A @c button, @c toggle, @c slider, @c progress_bar or @c image draws as
 * a panel and is built of named parts, plain panels and labels that
 * @ref expand_widgets adds as its first children, named
 * @c "<widget>/<part>" and given the part's name as a class, so a
 * stylesheet styles them (@c "slider .thumb") and the layout places them:
 * - a @c button's @c text, a label of its @c text (or @c text_key);
 * - a @c toggle's @c box holding its @c check, shown while the toggle is
 *   @c :selected, and its @c text (the class @c switch makes it a switch);
 * - a @c slider's @c track holding its @c fill and its @c thumb, placed
 *   at the value's fraction of the track;
 * - a @c progress_bar's @c fill, as wide as its value's share;
 * - an @c image has none: it draws its @c image texture at its aspect.
 *
 * The built-in stylesheet (@ref default_widget_stylesheet) comes first in
 * every document's cascade and gives them a plain dark look, the
 * @c :hover, @c :pressed, @c :disabled and @c :selected states included;
 * a game's sheets restyle any of it.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    /** @brief Whether a widget of @p kind takes pointer input: a button, a toggle or a slider. */
    ALPHA_API bool is_interactive(widget_kind kind);

    /** @brief The name of @p widget's part @p part: @c "<widget>/<part>". */
    ALPHA_API std::string part_name(std::string_view widget, std::string_view part);

    /**
     * @brief @p value held between @p min and @p max (in either order) and,
     *        with a positive @p step, moved to the nearest step from @p min.
     */
    ALPHA_API float snap_value(float value, float min, float max, float step);

    /** @brief Where @p value lies from @p min (0) to @p max (1), held to [0, 1]; 0 when they are equal. */
    ALPHA_API float value_fraction(float value, float min, float max);

    /** @brief A widget's value as its kind reads it: a slider's snapped, a toggle's 0 or 1, a progress bar's [0, 1]. */
    ALPHA_API float widget_value(const widget& entry);

    /** @brief A slider's range and step: its @c min, @c max and @c step, by default 0, 1 and none. */
    struct value_range
    {
        float min{0.0f};
        float max{1.0f};
        float step{0.0f};
    };

    /** @brief @p entry's range: a slider's own, and 0 to 1 for a toggle or progress bar. */
    ALPHA_API value_range range_of(const widget& entry);

    /**
     * @brief @p doc with the parts of each of its widgets of the kinds above
     *        added as its first children, each sized and placed by the
     *        built-in sheet and its value, and each image's texture set as
     *        its background image.
     */
    ALPHA_API document expand_widgets(const document& doc);

    /**
     * @brief Sets the value of @p entry, a widget of @p doc's expansion, to
     *        @p value as its kind holds it (@ref widget_value) and places its
     *        value's parts for it.
     * @return Whether the value changed.
     */
    ALPHA_API bool set_widget_value(widget& entry, float value);

    /** @brief The built-in look of the widget kinds and their parts, first in every document's cascade. */
    ALPHA_API const stylesheet& default_widget_stylesheet();
} // namespace rendering_engine::ui
