// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file text_shaping.hpp
 * @brief Text laid out as glyphs: UTF-8 decoded, split into lines and into
 *        runs of one direction, each run's codepoints given to the first
 *        face of a fallback chain that has them, and shaped with HarfBuzz.
 *
 * @ref shape_text turns a string into lines of glyphs in the order they are
 * drawn, left to right:
 * - each line (@c '\n' ends one; a @c '\r' is dropped) is a paragraph of its
 *   own, whose direction is the first strong character's (a letter of a
 *   left-to-right or a right-to-left script) unless the caller forces one;
 * - its characters get bidirectional levels by a subset of the Unicode
 *   bidirectional algorithm (@ref bidi_levels: the strong, weak and neutral
 *   types, with a number's separators and terminators, and the implicit
 *   levels, with no explicit embeddings, isolates or overrides), and its runs of one level are put in visual order
 *   (@ref visual_runs), so Arabic or Hebrew reads right to left, with the
 *   numbers and the Latin words inside it left to right;
 * - each run is cut where the script changes or where its codepoints need
 *   another face of the chain: a letter goes to the first face that has a
 *   glyph for it, a mark stays with the face of the letter it sits on, and
 *   a space or punctuation stays with the face before it when that face has
 *   it, so a word of one script keeps one face;
 * - each piece is shaped by its face (@c sdf_font::shape): Arabic's joining
 *   forms and ligatures, the marks' placement and the kerning come from the
 *   face's OpenType tables.
 * A codepoint no face of the chain has is left out of the line, and the
 * first one is reported in @ref shaped_text::first_missing.
 *
 * Positions are in units of the text's pixel height (the primary face's
 * ascent minus descent, the size a label draws at): a caller drawing at
 * @c size pixels multiplies them by @c size. A fallback face is drawn at
 * the primary face's em size, whatever its own vertical metrics, so a
 * script with tall ascenders and descenders (Arabic) is not drawn smaller
 * than the Latin text beside it; @ref shaped_glyph::scale maps its own
 * metrics (a rasterized glyph's bearing and size) into those units.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>

namespace assets
{
    class sdf_font;

    /** @brief Which way a run or a line of text reads. */
    enum class text_direction : std::uint8_t
    {
        left_to_right,
        right_to_left,
    };

    /** @brief The direction of a paragraph: its first strong character's, or one forced. */
    enum class paragraph_direction : std::uint8_t
    {
        automatic,
        left_to_right,
        right_to_left,
    };

    /**
     * @brief Decodes the UTF-8 @p text. A malformed, truncated, overlong or
     *        surrogate sequence decodes to U+FFFD, the replacement
     *        character, and consumes only its lead byte, so decoding
     *        resynchronises on the next one.
     */
    ALPHA_API std::u32string decode_utf8(std::string_view text);

    /**
     * @brief The bidirectional level of each codepoint of the paragraph
     *        @p text (see the file comment): even reads left to right, odd
     *        right to left. @p resolved, when given, receives the
     *        paragraph's direction.
     */
    ALPHA_API std::vector<std::uint8_t> bidi_levels(std::u32string_view text,
                                                    paragraph_direction direction = paragraph_direction::automatic,
                                                    text_direction* resolved = nullptr);

    /** @brief A run of codepoints of one bidirectional level, @c [begin, end). */
    struct bidi_run
    {
        std::size_t begin{0};
        std::size_t end{0};
        std::uint8_t level{0};

        text_direction direction() const noexcept
        {
            return (level & 1u) != 0 ? text_direction::right_to_left : text_direction::left_to_right;
        }
    };

    /**
     * @brief The runs of one level of the paragraph @p text, in the order
     *        they are drawn, left to right (a run's own codepoints read in
     *        its direction). @p resolved, when given, receives the
     *        paragraph's direction.
     */
    ALPHA_API std::vector<bidi_run> visual_runs(std::u32string_view text,
                                                paragraph_direction direction = paragraph_direction::automatic,
                                                text_direction* resolved = nullptr);

    /** @brief One glyph of shaped text. */
    struct shaped_glyph
    {
        /** @brief The face of the chain the glyph is from, by its index there. */
        std::uint32_t face{0};
        /** @brief The glyph's index in that face (never 0, the missing box). */
        std::uint32_t glyph{0};
        /** @brief The index in the line's codepoints of the first one the glyph stands for. */
        std::uint32_t cluster{0};
        /** @brief Where the glyph's pen sits from the line's start, in units of the pixel height. */
        float pen{0.0f};
        /** @brief Where the glyph sits from its pen, in units of the pixel height, @c y down. */
        core::math::vec2 offset{0.0f, 0.0f};
        /** @brief How far the pen moves on after the glyph, in units of the pixel height. */
        float advance{0.0f};
        /**
         * @brief Units of the pixel height per pixel at the glyph's face's
         *        own base size: what its rasterized metrics are multiplied
         *        by.
         */
        float scale{0.0f};
    };

    /** @brief One line of shaped text, its glyphs left to right. */
    struct shaped_line
    {
        std::vector<shaped_glyph> glyphs;
        /** @brief The line's advance, in units of the pixel height. */
        float width{0.0f};
        /** @brief The paragraph direction: a right-to-left line is aligned to the right. */
        text_direction direction{text_direction::left_to_right};
    };

    /** @brief Text shaped by @ref shape_text. */
    struct shaped_text
    {
        std::vector<shaped_line> lines;
        /** @brief The first codepoint no face of the chain has, which was left out. */
        std::optional<char32_t> first_missing;
    };

    /**
     * @brief Shapes the UTF-8 @p text with the fallback chain @p faces, the
     *        first face the primary one (see the file comment); empty text
     *        or an empty chain shapes no line.
     */
    ALPHA_API shaped_text shape_text(std::string_view text,
                                     std::span<const sdf_font* const> faces,
                                     paragraph_direction direction = paragraph_direction::automatic);
} // namespace assets
