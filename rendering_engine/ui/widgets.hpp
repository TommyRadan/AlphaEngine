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
 * - an @c image has none: it draws its @c image texture at its aspect;
 * - a @c scroll_view's @c viewport, clipping its @c content, which holds
 *   the view's own children in a column and moves up by the scroll
 *   offset, and its @c scrollbar holding a @c scroll_thumb as tall as the
 *   share of the content that shows;
 * - a @c list_view's @c viewport and @c content as tall as its @c items
 *   rows, the rows a copy each of its first child (its template, as tall
 *   as that child's size) named @c "<list>/row_<n>" with the template's
 *   descendants named under it, only as many as show at once
 *   (@ref row_slots), each placed at the item it shows and recycled as the
 *   list scrolls (@ref visible_rows), and its @c scrollbar;
 * - a @c tab_view's @c tabs, a button (@c tab) per page titled by its
 *   page's @c text or name, and its @c pages, the view's own children laid
 *   over each other, only the one its @c value selects shown;
 * - a @c dropdown's @c text, the text of the option its @c value selects,
 *   and its @c options, shown while it is open below it, a button
 *   (@c option, @c "<dropdown>/option_<n>") per child of the dropdown,
 *   titled by its @c text or name;
 * - a @c dialog's @c box, holding the dialog's own children, in the middle
 *   of the dialog, which is the scrim it shows over, shown while its
 *   @c value is 1;
 * - a @c text_field's @c selection behind its @c text, a label of its
 *   text (or of its @c placeholder, the field classed @c empty, while it
 *   has none), and over them an input method's @c composition underline
 *   and the @c caret, which the runtime places and shows while the field
 *   is @c :focus (rendering_engine/ui/text_edit.hpp holds its editing);
 * - any widget with a @c tooltip, its @c tooltip part, holding a
 *   @c tooltip_text label, below it and shown while the pointer rests on
 *   it (@ref set_tooltip_shown).
 *
 * The built-in stylesheet (@ref default_widget_stylesheet) comes first in
 * every document's cascade and gives them a plain dark look, the
 * @c :hover, @c :pressed, @c :disabled and @c :selected states included;
 * a game's sheets restyle any of it. A part paints over the widget it
 * belongs to and its children, but under the widgets after it; the
 * runtime raises a dropdown's options as it opens, a dialog as it opens
 * and a tooltip as it shows over everything.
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
    /** @brief Whether a widget of @p kind takes pointer input: a button, a toggle, a slider, a dropdown or a text
     * field. */
    ALPHA_API bool is_interactive(widget_kind kind);

    /** @brief Whether a widget of @p kind holds the pointer from the widgets under it while shown: a dialog. */
    ALPHA_API bool is_modal(widget_kind kind);

    /** @brief How many options a dropdown has: its children, or once expanded, its @c options part's. */
    ALPHA_API int option_count(const widget& dropdown);

    /** @brief Shows (@p open) or hides a dropdown's @c options. */
    ALPHA_API void set_dropdown_open(widget& dropdown, bool open);

    /** @brief Shows or hides the @c tooltip part of @p entry, which has a tooltip. */
    ALPHA_API void set_tooltip_shown(widget& entry, bool shown);

    /** @brief Whether a widget of @p kind scrolls: a scroll view or a list view. */
    ALPHA_API bool is_scrollable(widget_kind kind);

    /** @brief @p offset held to how far @p content points of content scrolls in a @p viewport: 0 to their difference.
     */
    ALPHA_API float clamp_scroll(float offset, float content, float viewport);

    /** @brief A scrolling widget's offset, in points from the content's top, and its inertia, in points a second. */
    struct scroll_motion
    {
        float offset{0.0f};
        float velocity{0.0f};
    };

    /**
     * @brief Advances @p motion by @p seconds: the offset moves by the
     *        velocity, which decays by @p friction a second and stops below
     *        a point a second, or at an end of the range.
     * @return Whether the offset moved.
     */
    ALPHA_API bool
    step_scroll(scroll_motion& motion, float seconds, float content, float viewport, float friction = 4.0f);

    /** @brief The items a list shows: the first, and how many from it. */
    struct row_window
    {
        int first{0};
        int count{0};

        bool operator==(const row_window&) const = default;
    };

    /**
     * @brief The items a list of @p items rows @p row_height tall shows at
     *        @p offset in its @p slots rows: from the one at the offset, as
     *        many as it has rows for and items left.
     */
    ALPHA_API row_window visible_rows(float offset, float row_height, int items, int slots);

    /** @brief A list view's row height: its template's (its first child's) height. */
    ALPHA_API float row_height(const widget& list);

    /** @brief How many rows a list view makes: enough to fill its height and one more, whatever its items. */
    ALPHA_API int row_slots(const widget& list);

    /** @brief A tab view's pages: its children, or once expanded, its @c pages part's. */
    ALPHA_API int page_count(const widget& tabs);

    /**
     * @brief Places @p view's content and scroll thumb for its scroll
     *        @p offset, its content @p content points tall in a viewport
     *        @p viewport tall; a list view's rows as well, each showing the
     *        item @p items_shown gives for it (-1 hiding it).
     * @return Whether a part moved.
     */
    ALPHA_API bool place_scroll(widget& view, float offset, float content, float viewport);

    /** @brief Gives the list view @p list @p items items: its content as tall as their rows. */
    ALPHA_API void set_list_items(widget& list, int items);

    /** @brief Shows item @p item (-1: none) in a list view's row @p slot, placed at its place in the content. */
    ALPHA_API void place_row(widget& list, int slot, int item);

    /** @brief The name of @p widget's part @p part: @c "<widget>/<part>". */
    ALPHA_API std::string part_name(std::string_view widget, std::string_view part);

    /**
     * @brief @p value held between @p min and @p max (in either order) and,
     *        with a positive @p step, moved to the nearest step from @p min.
     */
    ALPHA_API float snap_value(float value, float min, float max, float step);

    /** @brief Where @p value lies from @p min (0) to @p max (1), held to [0, 1]; 0 when they are equal. */
    ALPHA_API float value_fraction(float value, float min, float max);

    /**
     * @brief A widget's value as its kind reads it: a slider's snapped, a
     *        toggle's 0 or 1, a progress bar's [0, 1], a tab view's selected
     *        page or a dropdown's selected option, a whole number of them,
     *        a dialog's 1 while it is open, else 0.
     */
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
