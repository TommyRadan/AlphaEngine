// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sdf_font.hpp
 * @brief A TrueType face that rasterizes glyphs as signed distance fields on demand.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>

namespace assets
{
    /**
     * @brief How a glyph moves the pen and where its bitmap sits, in pixels
     *        at the face's @ref sdf_font::base_size, in the UI's y-down
     *        convention.
     *
     * The pen sits on the baseline; @ref bearing is the offset from the pen
     * to the top-left corner of the glyph's bitmap (its @c y is negative for
     * ink above the baseline) and @ref size is the bitmap's extent, both
     * including the field's padding; @ref advance moves the pen on to the
     * next glyph before kerning. A blank glyph (the space) has a zero
     * @ref size but still advances.
     */
    struct sdf_glyph_metrics
    {
        float advance{0.0f};
        core::math::vec2 bearing{0.0f, 0.0f};
        core::math::vec2 size{0.0f, 0.0f};
    };

    /** @brief One glyph of a shaped run (see @ref sdf_font::shape). */
    struct sdf_shaped_glyph
    {
        /** @brief The glyph's index in the face; 0 is the face's "missing" box. */
        std::uint32_t glyph{0};
        /** @brief The index in the shaped text of the first codepoint the glyph stands for. */
        std::uint32_t cluster{0};
        /** @brief How far the pen moves on after the glyph, in pixels at the face's base size. */
        float advance{0.0f};
        /** @brief Where the glyph sits from the pen, in pixels at the base size, @c y down. */
        core::math::vec2 offset{0.0f, 0.0f};
    };

    /** @brief One glyph rasterized as a signed distance field, and its metrics. */
    struct sdf_glyph
    {
        sdf_glyph_metrics metrics;
        std::uint32_t width{0};
        std::uint32_t height{0};
        // One byte per texel, rows of @ref width, top row first: 128 on the
        // outline, rising inside the glyph and falling outside it by
        // @c 128 / sdf_font::spread() per pixel (see @ref sdf_font).
        std::vector<std::uint8_t> distances;
    };

    /**
     * @brief A TrueType face that rasterizes any glyph it has, when asked,
     *        as a single-channel signed distance field (SDF).
     *
     * Reads the file through the virtual filesystem and keeps it, parsed by
     * stb_truetype and by HarfBuzz (which shapes text with it, @ref shape),
     * for its lifetime, so a glyph of any codepoint the face
     * covers can be rasterized at any time; nothing is rasterized up front.
     * Every field is rasterized at one @ref base_size and padded by
     * @ref spread pixels on each side: a texel holds the distance from its
     * centre to the outline, 128 on it, +1 every @c spread / 128 pixels
     * inward and -1 as far outward, clamped to [0, 255], so a field covers
     * @ref spread pixels either side of the outline. Because the distance
     * scales with the quad it is drawn on, one field draws text at any size:
     * a shader keeps the texels at or above the midpoint, smoothed over one
     * screen pixel, and the edge stays sharp when the text is scaled up or
     * down. A single channel rounds sharp corners a little at large
     * magnifications, which multi-channel fields avoid at the price of a
     * generator stb_truetype does not have.
     *
     * Metrics, kerning and the vertical metrics are in pixels at
     * @ref base_size; a caller drawing at another size scales them by
     * @c size / base_size().
     *
     * The constructor throws @c std::runtime_error (after logging) when the
     * file cannot be read or is not a font stb_truetype accepts.
     * Move-only.
     */
    class ALPHA_API sdf_font
    {
    public:
        static constexpr float default_base_size = 32.0f;
        static constexpr float default_spread = 4.0f;

        explicit sdf_font(const std::string& filename,
                          float base_size = default_base_size,
                          float spread = default_spread);
        ~sdf_font();

        sdf_font(sdf_font&&) noexcept;
        sdf_font& operator=(sdf_font&&) noexcept;
        sdf_font(const sdf_font&) = delete;
        sdf_font& operator=(const sdf_font&) = delete;

        /** @brief Whether the face has a glyph for @p codepoint (rather than its "missing" box). */
        bool has_glyph(char32_t codepoint) const;

        /** @brief The index of @p codepoint's glyph in the face, 0 (the "missing" box) for none. */
        std::uint32_t glyph_index(char32_t codepoint) const;

        /**
         * @brief Rasterizes the field of the glyph at @p index, as
         *        @ref rasterize does a codepoint's: @c std::nullopt for an
         *        index the face does not have, metrics and no texels for a
         *        blank glyph. The text shaper (assets/text_shaping.hpp) names
         *        glyphs by index, since a shaped glyph (a joining form, a
         *        ligature) may stand for no codepoint of its own.
         */
        std::optional<sdf_glyph> rasterize_glyph(std::uint32_t index) const;

        /**
         * @brief Shapes the codepoints @p begin to @p end of @p text with
         *        HarfBuzz, the rest of @p text the context they join and
         *        reorder against, as a run of one direction and script
         *        (@p script, an ISO 15924 tag such as @c 'Arab'; 0 guesses it
         *        from the run), in the order they are drawn: left to right,
         *        so the last codepoint of a right-to-left run comes first.
         *        Kerning and every other positioning the face's OpenType
         *        tables hold are applied. Positions are in pixels at
         *        @ref base_size, with @c y down; a glyph's @c cluster is the
         *        index in @p text of the first codepoint it stands for.
         */
        std::vector<sdf_shaped_glyph> shape(const std::u32string& text,
                                            std::size_t begin,
                                            std::size_t end,
                                            bool right_to_left,
                                            std::uint32_t script = 0) const;

        /**
         * @brief Rasterizes @p codepoint's distance field, or returns
         *        @c std::nullopt when the face has no glyph for it. A blank
         *        glyph has metrics and no texels.
         */
        std::optional<sdf_glyph> rasterize(char32_t codepoint) const;

        /**
         * @brief The kerning adjustment in pixels to add to the pen between
         *        @p left and @p right (usually negative); 0 for a pair the
         *        face does not kern.
         */
        float kerning(char32_t left, char32_t right) const;

        /** @brief The pixel height the fields are rasterized at: ascent minus descent. */
        float base_size() const noexcept;

        /**
         * @brief The face's em, in pixels at @ref base_size: the size its
         *        glyphs are designed on, which @ref base_size, its ascent
         *        to descent, exceeds by however tall its vertical metrics
         *        are.
         */
        float em_size() const noexcept;

        /** @brief How far, in pixels at @ref base_size, a field reaches either side of the outline. */
        float spread() const noexcept;

        /** @brief Baseline to the top of the tallest ink, in pixels (positive). */
        float ascent() const noexcept;

        /** @brief Baseline to the bottom of the lowest ink, in pixels (zero or negative). */
        float descent() const noexcept;

        /** @brief Baseline-to-baseline distance between two lines of text, in pixels. */
        float line_height() const noexcept;

        /** @brief The file the face was read from. */
        const std::string& filename() const noexcept;

    private:
        // The parsed face and the bytes stb_truetype reads in place.
        struct face;
        std::unique_ptr<face> m_face;
        std::string m_filename;
        float m_base_size{0.0f};
        float m_spread{0.0f};
        float m_scale{0.0f};
        float m_ascent{0.0f};
        float m_descent{0.0f};
        float m_line_height{0.0f};
        float m_em_size{0.0f};
    };
} // namespace assets
