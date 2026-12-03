// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sdf_font.hpp
 * @brief A TrueType face that rasterizes glyphs as signed distance fields on demand.
 */

#pragma once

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
     * stb_truetype, for its lifetime, so a glyph of any codepoint the face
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
    };
} // namespace assets
