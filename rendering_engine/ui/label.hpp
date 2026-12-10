// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/element.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/rich_text.hpp>
#include <rendering_engine/ui/sprite_batch.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace assets
{
    struct icon_atlas;
    struct shaped_line;
} // namespace assets

namespace rendering_engine
{
    struct texture_asset;
    struct font_asset;
    struct font_glyph;
    struct ui_material;
} // namespace rendering_engine

namespace rendering_engine::ui
{
    /**
     * @brief The lines @p text breaks into at a width of @p max_width:
     *        each @c '\n' starts a line, and a line longer than the width
     *        breaks at the last space that keeps it within it, as measured
     *        by @p width_of. A word longer than the width keeps a line of
     *        its own.
     */
    ALPHA_API std::vector<std::string>
    wrap_lines(std::string_view text, float max_width, const std::function<float(std::string_view)>& width_of);

    /**
     * @brief A block of text at any pixel size, drawn from a font's
     *        distance-field glyph cache.
     *
     * The text is UTF-8; @c '\n' starts a new line (a @c '\r' is ignored).
     * It is shaped by assets::shape_text with the font and its fallbacks
     * (@c font_asset::fallbacks): each line read in its own direction,
     * right-to-left scripts and the numbers in them ordered as they read,
     * each codepoint drawn from the first face of the chain that has it,
     * Arabic joined and every face's kerning applied. Each line sits on its
     * own baseline, a line height below the last (the font's own vertical
     * metrics), the first one an ascent below the top of the block, and a
     * right-to-left line is aligned to the block's right edge; every metric
     * is scaled from its face's base size to @ref get_font_size. A
     * codepoint no face of the chain has is skipped (logged once per label).
     * Glyphs are rasterized into their font's cache the first time any text
     * needs them, whatever script they belong to.
     *
     * With a wrap width (@ref set_wrap_width), a line longer than it breaks
     * at its last space that keeps it within it (@ref wrap_lines), each
     * line measured as it is shaped, so a right-to-left line breaks the same
     * way; @ref measure gives the size the text takes at a width without
     * laying it out.
     *
     * Every glyph is a quad on the label's own @ref sprite_batch, sampling
     * the cache page its field was packed into, so a label is one draw per
     * page it uses — one for any text whose glyphs share a page. It draws
     * with the distance-field ui material (@c renderer::get_ui_text_material),
     * which turns the field into a smooth edge one screen pixel wide at any
     * size. The layout is redone only when the text or the size changes,
     * and the quads only when the layout, colour or placement does; where
     * the block lands is resolved
     * in the vertex shader from its anchor and the live drawable size.
     * The placement is a @ref layout_rect whose size is the laid-out
     * block (@ref get_size): the pivot is a fraction of the block, so a
     * centred pivot centres the text on its position. It starts at the
     * drawable's top-left corner, pivot top-left, in opaque white. A
     * @c runtime::ui_element_component draws it.
     */
    struct ALPHA_API label : public element
    {
        // @p font supplies the glyphs and metrics and is held for the
        // label's lifetime; @p mat is the distance-field ui material (not
        // owned); @p font_size is the text's pixel height (ascent minus
        // descent).
        label(std::shared_ptr<font_asset> font, ui_material* mat, float font_size, const std::string& text = {});

        /**
         * @brief A new label on the constructor's terms, made in the engine's
         *        code. Game code makes one this way: one a game module library
         *        made itself may carry the library's copy of its virtual table
         *        (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<label>
        create(std::shared_ptr<font_asset> font, ui_material* mat, float font_size, const std::string& text = {});

        ~label() override;

        label(const label&) = delete;
        label& operator=(const label&) = delete;

        void set_text(const std::string& text);
        const std::string& get_text() const;

        /** @brief Lays the text out again in @p font; a null font is refused. */
        void set_font(std::shared_ptr<font_asset> font);
        const std::shared_ptr<font_asset>& get_font() const;

        /** @brief Wraps the text to @p width pixels; 0 breaks lines only at @c '\n'. */
        void set_wrap_width(float width);
        float get_wrap_width() const;

        /** @brief The pixel size the text takes wrapped to @p wrap_width (0: at @c '\n' only), in its font and size. */
        core::math::vec2 measure(float wrap_width) const;

        /**
         * @brief Reads the text as markup (@p rich: colour, bold, italic,
         *        size and icons, rendering_engine/ui/rich_text.hpp) or as
         *        it is.
         */
        void set_rich(bool rich);
        bool is_rich() const;

        /**
         * @brief The faces of rich text's bold, italic and bold italic
         *        runs; a null one draws the label's font thickened, slanted
         *        or both. Each falls back as its own font does.
         */
        void set_styled_fonts(std::shared_ptr<font_asset> bold,
                              std::shared_ptr<font_asset> italic,
                              std::shared_ptr<font_asset> bold_italic);

        /** @brief The atlas rich text's icons come from and its texture, held while drawn; null for none. */
        void set_icons(std::shared_ptr<const assets::icon_atlas> atlas, std::shared_ptr<texture_asset> texture);

        /**
         * @brief What names the icons of rich text's @c [action=...] prompts
         *        (rendering_engine/ui/rich_text.hpp); none leaves them out.
         */
        void set_prompt_resolver(prompt_resolver prompts);

        /** @brief Lays rich text holding a prompt out again, for a prompt that may show another icon now. */
        void refresh_prompts();

        /** @brief Pixels per point of rich text's @c [size] (the UI's scale). */
        void set_point_scale(float scale);

        /**
         * @brief Cuts each line wider than @p width pixels at its end for an
         *        ellipsis (0: none); the label is then no wider than it.
         */
        void set_ellipsis_width(float width);
        float get_ellipsis_width() const;

        /**
         * @brief Shapes @p text as one line in the label's font and its
         *        fallbacks into @p line (empty for empty text): its glyphs'
         *        pens and advances in units of the pixel height, which
         *        @ref get_font_size turns into pixels.
         */
        void shape_line(std::string_view text, assets::shaped_line& line) const;

        /** @brief Advances whenever what the text measures may have changed: its text, font, size or wrap width. */
        std::uint64_t content_revision() const noexcept
        {
            return m_content_revision;
        }

        /** @brief The text's pixel height, ascent minus descent; positive. */
        void set_font_size(float font_size);
        float get_font_size() const;

        /** @brief The text colour; the glyphs' coverage becomes its alpha. */
        void set_color(const assets::color& color);
        const assets::color& get_color() const;

        /**
         * @brief Draws the text along @p gradient (rendering_engine/ui/gradient.hpp)
         *        across the box its glyphs cover, each glyph's corners
         *        coloured where they fall along it, at the text colour's
         *        opacity; nothing for the text colour. A rich run's own
         *        colour and an icon keep theirs.
         */
        void set_text_gradient(const std::optional<style_gradient>& gradient);

        /**
         * @brief Casts @p shadows of the text (rendering_engine/ui/shadow.hpp),
         *        their lengths in pixels, the first on top, under its
         *        outline and glyphs: copies of the glyphs moved by each
         *        one's offset, widened by the outline and softened by its
         *        blur through the distance field, at the text colour's
         *        opacity. Icons cast none.
         */
        void set_text_shadows(std::vector<style_shadow> shadows);
        const std::vector<style_shadow>& get_text_shadows() const;

        /**
         * @brief Draws an outline @p width pixels wide in @p color around the
         *        glyphs, under them (0: none), as far as the font's
         *        distance field reaches past them.
         */
        void set_text_outline(float width, const assets::color& color);

        // Placement; see @ref layout_rect. @ref set_anchor pins both
        // anchors to @p anchor (text does not stretch).
        void set_position(const core::math::vec2& position);
        void set_anchor(const core::math::vec2& anchor);
        void set_pivot(const core::math::vec2& pivot);
        void set_rotation(float radians);
        const layout_rect& get_rect() const;

        /** @brief Pixel size of the laid-out block: the widest line by the lines' extent. */
        core::math::vec2 get_size() const;
        float get_width() const;

        /**
         * @brief Hit test of the text block against @p drawable, the rect
         *        it is placed in (see @ref drawable_rect): whether @p point,
         *        in UI pixels (a mouse position goes through
         *        @ref window_to_pixels first), lies on it.
         */
        bool contains(const rect& drawable, const core::math::vec2& point) const;

        /**
         * @brief Lays the text out again when the font's fallback chain
         *        changed since it was laid out (@c font_asset::set_fallbacks).
         */
        void refresh() override;

        /** @brief The glyph quads, rebuilt first if the text, colour or placement changed. */
        ui_element_data capture_quads() override;

    private:
        // One glyph's quad, in pixels from the block's top-left corner,
        // and the cached glyph it samples.
        struct glyph_quad
        {
            // The glyph's field and where it sits in the font's cache.
            const font_glyph* glyph{nullptr};
            core::math::vec2 min;
            core::math::vec2 max;
            // Where its pen enters and leaves, in pixels from the block's left, and its line.
            float left{0.0f};
            float right{0.0f};
            std::size_t line{0};
            float baseline{0.0f};
            // Rich text: a colour of its own, the weight and slant of a synthetic bold or italic, and for an icon
            // its texture and uv rect (and no glyph).
            std::optional<assets::color> color;
            float weight{0.0f};
            float skew{0.0f};
            gpu::texture icon{};
            core::math::vec2 uv_min{0.0f, 0.0f};
            core::math::vec2 uv_max{1.0f, 1.0f};
        };

        // Lays m_text out at m_font_size into m_glyphs and m_rect.size.
        void layout();

        // Lays rich text out, wrapped to @p wrap_width (0: at line breaks alone), into @p out when it is given, and
        // returns the block's size. Its runs follow each other left to right.
        core::math::vec2 layout_rich(float wrap_width, std::vector<glyph_quad>* out) const;

        // Cuts every line wider than m_ellipsis_width for an ellipsis, given whether each line reads right to left.
        void apply_ellipsis(const std::vector<bool>& right_to_left);

        // The font of a rich run, its face with its fallbacks, and whether it is drawn thickened and slanted.
        struct run_font
        {
            font_asset* font{nullptr};
            std::vector<font_asset*> chain;
            bool synthetic_bold{false};
            bool synthetic_italic{false};
        };
        run_font font_for(bool bold, bool italic) const;

        std::shared_ptr<font_asset> m_font;
        // The fallbacks the text was laid out with, held as long as the
        // glyphs and page textures of theirs it draws are, and the font's
        // fallback revision then.
        std::vector<std::shared_ptr<font_asset>> m_fallbacks;
        std::uint64_t m_fallback_revision{0};
        sprite_batch m_batch;
        std::string m_text;
        float m_font_size{16.0f};
        float m_wrap_width{0.0f};
        std::uint64_t m_content_revision{1};
        layout_rect m_rect;
        assets::color m_color{255, 255, 255, 255};
        std::optional<style_gradient> m_text_gradient;
        std::vector<style_shadow> m_text_shadows;
        float m_outline_width{0.0f};
        assets::color m_outline_color{0, 0, 0, 255};
        std::vector<glyph_quad> m_glyphs;
        // Whether the batch's quads are out of date.
        bool m_dirty{true};
        // The first codepoint the face lacks is logged once per label
        // rather than on every layout.
        bool m_warned_missing_glyph{false};
        bool m_rich{false};
        std::shared_ptr<font_asset> m_bold;
        std::shared_ptr<font_asset> m_italic;
        std::shared_ptr<font_asset> m_bold_italic;
        std::shared_ptr<const assets::icon_atlas> m_icon_atlas;
        std::shared_ptr<texture_asset> m_icon_texture;
        float m_point_scale{1.0f};
        float m_ellipsis_width{0.0f};
        prompt_resolver m_prompts;
    };
} // namespace rendering_engine::ui
