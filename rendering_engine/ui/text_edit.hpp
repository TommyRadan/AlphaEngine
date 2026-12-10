// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file text_edit.hpp
 * @brief The editing model of a one-line text field and the caret's place
 *        in its shaped text.
 *
 * Text is held as codepoints. The caret and the selection's other end (the
 * anchor) stand between clusters: the units the shaper drew as one (a base
 * letter and its marks, a ligature), whose boundaries the field takes from
 * its shaped text (@ref cluster_boundaries), so moving and deleting never
 * split one. The caret moves in the text's logical order; where it is
 * drawn follows the direction of the run it stands in (@ref caret_offset),
 * so in mixed-direction text it sits where the next character typed will
 * appear.
 *
 * An input method's composition (@c core::text_editing) is shown at the
 * caret until it commits, as typed text, or ends. Every edit can be
 * undone, consecutive typing as one step; a length limit cuts what is
 * inserted, and a password field shows a @c '*' for each codepoint.
 */

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <assets/text_shaping.hpp>
#include <core/export.hpp>

namespace rendering_engine::ui
{
    /** @brief @p text as UTF-8. */
    ALPHA_API std::string encode_utf8(std::u32string_view text);

    /**
     * @brief Where a caret may stand in @p line, shaped from @p length
     *        codepoints: 0, every cluster's start, and @p length, in order.
     */
    ALPHA_API std::vector<std::size_t> cluster_boundaries(const assets::shaped_line& line, std::size_t length);

    /**
     * @brief Where the caret before codepoint @p index of @p text, shaped as
     *        @p line, is drawn: units of the pixel height from the line's
     *        start. Before a left-to-right character it is at the glyph's
     *        left edge, before a right-to-left one at its right edge; at the
     *        end, after the last character's trailing edge. An index inside
     *        a cluster stands at the cluster's start.
     */
    ALPHA_API float caret_offset(const assets::shaped_line& line, std::u32string_view text, std::size_t index);

    /** @brief The caret boundary of @p line whose @ref caret_offset is nearest @p offset. */
    ALPHA_API std::size_t caret_index_at(const assets::shaped_line& line, std::u32string_view text, float offset);

    /** @brief The editing state of a one-line text field. */
    struct ALPHA_API text_edit
    {
        /** @brief The text, as codepoints. */
        std::u32string text;
        /** @brief The caret, in codepoints from the start. */
        std::size_t caret{0};
        /** @brief The selection's other end; equal to @ref caret for none. */
        std::size_t anchor{0};
        /** @brief An input method's composition, shown at the caret; empty for none. */
        std::u32string composition;
        /** @brief The composition's own cursor, in its codepoints. */
        std::size_t composition_caret{0};
        /** @brief The most codepoints the text holds; 0 for no limit. */
        std::size_t max_length{0};
        /** @brief Whether the text shows as @c '*'s. */
        bool password{false};

        /** @brief Replaces the text with @p utf8, the caret at its end, the undo history cleared. */
        void assign(std::string_view utf8);

        /** @brief The text as UTF-8. */
        std::string utf8() const;

        /** @brief Where the caret may stand, as @ref cluster_boundaries gives; every codepoint while unset. */
        void set_boundaries(std::vector<std::size_t> boundaries);

        /** @brief The selection's start and end, in codepoints; equal for none. */
        std::pair<std::size_t, std::size_t> selection() const;

        /** @brief Whether anything is selected. */
        bool has_selection() const;

        /** @brief The selected text, as UTF-8. */
        std::string selected() const;

        /**
         * @brief Types @p utf8 at the caret, in place of the selection, cut
         *        to the length limit, without line breaks or other control
         *        characters.
         * @return Whether the text changed.
         */
        bool insert(std::string_view utf8);

        /** @brief Deletes the selection, or the cluster before the caret; whether the text changed. */
        bool erase_back();

        /** @brief Deletes the selection, or the cluster after the caret; whether the text changed. */
        bool erase_forward();

        /** @brief Moves the caret a cluster back (@p step -1) or on (1), extending the selection with @p extend. */
        void move(int step, bool extend);

        /** @brief Moves the caret to the start or the end of the text. */
        void move_to_end(bool end, bool extend);

        /** @brief Puts the caret at @p index (held to the text), extending the selection with @p extend. */
        void set_caret(std::size_t index, bool extend);

        /** @brief Selects the whole text. */
        void select_all();

        /** @brief Deletes the selection and gives it back as UTF-8, for the clipboard. */
        std::string cut();

        /** @brief Undoes the last edit; false when there is none. */
        bool undo();

        /** @brief Redoes the last edit undone; false when there is none. */
        bool redo();

        /** @brief Shows @p utf8 as the input method's composition, its cursor at @p cursor codepoints. */
        void set_composition(std::string_view utf8, std::size_t cursor);

        /** @brief What the field shows: the text with the composition at the caret, or @c '*'s for a password. */
        std::u32string display() const;

        /** @brief Where the caret is in @ref display, the composition's cursor counted. */
        std::size_t display_caret() const;

    private:
        struct snapshot
        {
            std::u32string text;
            std::size_t caret{0};
            std::size_t anchor{0};
        };

        // Remembers the state before an edit; consecutive typing at the caret goes into one step.
        void remember(bool typing);
        void erase_range(std::size_t begin, std::size_t end);
        std::size_t step_from(std::size_t index, int step) const;

        std::vector<std::size_t> m_boundaries;
        std::vector<snapshot> m_undo;
        std::vector<snapshot> m_redo;
        // Whether the last edit was typing that ended at the caret, which the next keystroke joins.
        bool m_typing{false};
    };
} // namespace rendering_engine::ui
