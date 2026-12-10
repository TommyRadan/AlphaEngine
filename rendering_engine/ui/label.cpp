// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/label.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include <assets/icon_atlas.hpp>
#include <assets/text_shaping.hpp>
#include <core/log.hpp>
#include <rendering_engine/resources/font_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/ui/gradient.hpp>
#include <rendering_engine/ui/rich_text.hpp>
#include <rendering_engine/ui/shadow.hpp>

namespace
{
    // The faces a label shapes with: its font's, then its fallbacks'.
    std::vector<const assets::sdf_font*>
    faces_of(const rendering_engine::font_asset& font,
             const std::vector<std::shared_ptr<rendering_engine::font_asset>>& fallbacks)
    {
        std::vector<const assets::sdf_font*> faces{&font.face()};
        for (const std::shared_ptr<rendering_engine::font_asset>& fallback : fallbacks)
        {
            faces.push_back(&fallback->face());
        }
        return faces;
    }

    // @p text with a '\n' at each place it wraps to @p wrap_width pixels (none for 0).
    std::string wrapped(const std::string& text,
                        float wrap_width,
                        const std::vector<const assets::sdf_font*>& faces,
                        float font_size)
    {
        if (!(wrap_width > 0.0f))
        {
            return text;
        }
        const std::vector<std::string> lines = rendering_engine::ui::wrap_lines(
            text,
            wrap_width,
            [&faces, font_size](std::string_view line)
            {
                const assets::shaped_text shaped = assets::shape_text(line, faces);
                return shaped.lines.empty() ? 0.0f : shaped.lines.front().width * font_size;
            });
        std::string out;
        for (std::size_t line = 0; line < lines.size(); ++line)
        {
            out += line == 0 ? "" : "\n";
            out += lines[line];
        }
        return out;
    }
} // namespace

rendering_engine::ui::label::label(std::shared_ptr<font_asset> font,
                                   ui_material* mat,
                                   float font_size,
                                   const std::string& text)
    : m_font{std::move(font)}, m_batch{mat}, m_text{text},
      m_rect{layout_rect::anchored(
          anchor::top_left, anchor::top_left, core::math::vec2{0.0f, 0.0f}, core::math::vec2{0.0f, 0.0f})}
{
    if (font_size > 0.0f)
    {
        m_font_size = font_size;
    }
    else
    {
        LOG_WRN("label: invalid font size %g; drawing at %g px",
                static_cast<double>(font_size),
                static_cast<double>(m_font_size));
    }
    layout();
}

rendering_engine::ui::label::~label() = default;

void rendering_engine::ui::label::set_font_size(float font_size)
{
    // Negated, so a NaN is refused too.
    if (!(font_size > 0.0f))
    {
        LOG_WRN("label: invalid font size %g; keeping %g px",
                static_cast<double>(font_size),
                static_cast<double>(m_font_size));
        return;
    }
    if (font_size == m_font_size)
    {
        return;
    }
    m_font_size = font_size;
    layout();
}

void rendering_engine::ui::label::set_font(std::shared_ptr<font_asset> font)
{
    if (font == nullptr || font == m_font)
    {
        return;
    }
    m_font = std::move(font);
    m_warned_missing_glyph = false;
    layout();
}

void rendering_engine::ui::label::set_wrap_width(float width)
{
    const float wrap = width > 0.0f ? width : 0.0f;
    if (wrap == m_wrap_width)
    {
        return;
    }
    m_wrap_width = wrap;
    layout();
}

float rendering_engine::ui::label::get_wrap_width() const
{
    return m_wrap_width;
}

void rendering_engine::ui::label::shape_line(std::string_view text, assets::shaped_line& line) const
{
    line = assets::shaped_line{};
    if (m_font == nullptr)
    {
        return;
    }
    const std::vector<const assets::sdf_font*> faces = faces_of(*m_font, m_font->fallbacks());
    assets::shaped_text shaped = assets::shape_text(text, faces);
    if (!shaped.lines.empty())
    {
        line = std::move(shaped.lines.front());
    }
}

core::math::vec2 rendering_engine::ui::label::measure(float wrap_width) const
{
    if (m_font == nullptr)
    {
        return core::math::vec2{0.0f, 0.0f};
    }
    if (m_rich)
    {
        return layout_rich(wrap_width, nullptr);
    }
    const std::vector<const assets::sdf_font*> faces = faces_of(*m_font, m_font->fallbacks());
    const assets::shaped_text shaped = assets::shape_text(wrapped(m_text, wrap_width, faces, m_font_size), faces);
    const assets::sdf_font& face = m_font->face();
    const float scale = m_font_size / face.base_size();
    float widest = 0.0f;
    for (const assets::shaped_line& line : shaped.lines)
    {
        widest = std::max(widest, line.width * m_font_size);
    }
    const float height = shaped.lines.empty()
                             ? 0.0f
                             : static_cast<float>(shaped.lines.size() - 1) * face.line_height() * scale +
                                   (face.ascent() - face.descent()) * scale;
    return core::math::vec2{std::ceil(widest), std::ceil(height)};
}

const std::shared_ptr<rendering_engine::font_asset>& rendering_engine::ui::label::get_font() const
{
    return m_font;
}

float rendering_engine::ui::label::get_font_size() const
{
    return m_font_size;
}

void rendering_engine::ui::label::set_text(const std::string& text)
{
    if (text == m_text)
    {
        return;
    }
    m_text = text;
    layout();
}

const std::string& rendering_engine::ui::label::get_text() const
{
    return m_text;
}

void rendering_engine::ui::label::set_color(const assets::color& color)
{
    m_color = color;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::label::set_text_gradient(const std::optional<style_gradient>& gradient)
{
    if (m_text_gradient == gradient)
    {
        return;
    }
    m_text_gradient = gradient;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::label::set_text_shadows(std::vector<style_shadow> shadows)
{
    if (m_text_shadows == shadows)
    {
        return;
    }
    m_text_shadows = std::move(shadows);
    m_dirty = true;
    changed();
}

const std::vector<rendering_engine::ui::style_shadow>& rendering_engine::ui::label::get_text_shadows() const
{
    return m_text_shadows;
}

void rendering_engine::ui::label::set_text_outline(float width, const assets::color& color)
{
    width = std::max(width, 0.0f);
    if (m_outline_width == width && m_outline_color.r == color.r && m_outline_color.g == color.g &&
        m_outline_color.b == color.b && m_outline_color.a == color.a)
    {
        return;
    }
    m_outline_width = width;
    m_outline_color = color;
    m_dirty = true;
    changed();
}

const assets::color& rendering_engine::ui::label::get_color() const
{
    return m_color;
}

void rendering_engine::ui::label::set_position(const core::math::vec2& position)
{
    m_rect.position = position;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::label::set_anchor(const core::math::vec2& anchor)
{
    m_rect.anchor_min = anchor;
    m_rect.anchor_max = anchor;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::label::set_pivot(const core::math::vec2& pivot)
{
    m_rect.pivot = pivot;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::label::set_rotation(float radians)
{
    m_rect.rotation = radians;
    m_dirty = true;
    changed();
}

const rendering_engine::ui::layout_rect& rendering_engine::ui::label::get_rect() const
{
    return m_rect;
}

core::math::vec2 rendering_engine::ui::label::get_size() const
{
    return m_rect.size;
}

float rendering_engine::ui::label::get_width() const
{
    return m_rect.size.x;
}

bool rendering_engine::ui::label::contains(const rect& drawable, const core::math::vec2& point) const
{
    return m_rect.contains(drawable, point) && clip_contains(drawable, point);
}

std::vector<std::string> rendering_engine::ui::wrap_lines(std::string_view text,
                                                          float max_width,
                                                          const std::function<float(std::string_view)>& width_of)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= text.size())
    {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
        {
            end = text.size();
        }
        std::string_view paragraph = text.substr(start, end - start);
        if (!paragraph.empty() && paragraph.back() == '\r')
        {
            paragraph.remove_suffix(1);
        }
        std::string line;
        std::size_t word_start = 0;
        while (word_start <= paragraph.size())
        {
            std::size_t word_end = paragraph.find(' ', word_start);
            if (word_end == std::string_view::npos)
            {
                word_end = paragraph.size();
            }
            const std::string_view word = paragraph.substr(word_start, word_end - word_start);
            std::string candidate = line;
            if (!candidate.empty())
            {
                candidate += ' ';
            }
            candidate += word;
            if (line.empty() || width_of(candidate) <= max_width)
            {
                line = std::move(candidate);
            }
            else
            {
                lines.push_back(std::move(line));
                line = std::string{word};
            }
            word_start = word_end + 1;
        }
        lines.push_back(std::move(line));
        start = end + 1;
    }
    return lines;
}

void rendering_engine::ui::label::layout()
{
    m_glyphs.clear();
    m_dirty = true;
    ++m_content_revision;
    changed();
    if (m_font == nullptr)
    {
        m_rect.size = core::math::vec2{0.0f, 0.0f};
        return;
    }

    // The font, then its fallbacks: the chain the text is shaped with,
    // held while the quads use its glyphs.
    m_fallbacks = m_font->fallbacks();
    m_fallback_revision = m_font->fallback_revision();
    std::vector<font_asset*> chain{m_font.get()};
    for (const std::shared_ptr<font_asset>& fallback : m_fallbacks)
    {
        chain.push_back(fallback.get());
    }
    if (m_rich)
    {
        m_rect.size = layout_rich(m_wrap_width, &m_glyphs);
        std::size_t lines = 0;
        for (const glyph_quad& glyph : m_glyphs)
        {
            lines = std::max(lines, glyph.line + 1);
        }
        apply_ellipsis(std::vector<bool>(lines, false));
        // Every face the runs drew from reaches its page textures before the quads are captured.
        for (const bool bold : {false, true})
        {
            for (const bool italic : {false, true})
            {
                for (font_asset* font : font_for(bold, italic).chain)
                {
                    font->upload();
                }
            }
        }
        if (m_ellipsis_width > 0.0f)
        {
            m_rect.size.x = std::min(m_rect.size.x, m_ellipsis_width);
        }
        return;
    }
    const std::vector<const assets::sdf_font*> faces = faces_of(*m_font, m_fallbacks);
    const assets::shaped_text shaped = assets::shape_text(wrapped(m_text, m_wrap_width, faces, m_font_size), faces);
    if (shaped.first_missing && !m_warned_missing_glyph)
    {
        LOG_WRN("label: no font of its chain has a glyph for U+%04X in \"%s\"; skipping it",
                static_cast<unsigned>(*shaped.first_missing),
                m_text.c_str());
        m_warned_missing_glyph = true;
    }

    // The primary face's vertical metrics place the lines; a face's own
    // metrics are at its base size, and everything is scaled to the label's.
    const assets::sdf_font& face = m_font->face();
    const float scale = m_font_size / face.base_size();
    const float ascent = face.ascent() * scale;
    const float descent = face.descent() * scale;
    const float line_height = face.line_height() * scale;

    float widest = 0.0f;
    for (const assets::shaped_line& line : shaped.lines)
    {
        widest = std::max(widest, line.width * m_font_size);
    }
    for (std::size_t line = 0; line < shaped.lines.size(); ++line)
    {
        const assets::shaped_line& shaped_line = shaped.lines[line];
        // A right-to-left line is aligned to the right of the block.
        const float start = shaped_line.direction == assets::text_direction::right_to_left
                                ? widest - shaped_line.width * m_font_size
                                : 0.0f;
        // The baseline sits on a whole pixel, so every line's text lands
        // the same way on the pixel grid.
        const float baseline = std::round(ascent + static_cast<float>(line) * line_height);
        for (const assets::shaped_glyph& shaped_glyph : shaped_line.glyphs)
        {
            font_asset& font = *chain[shaped_glyph.face];
            const font_glyph* glyph = font.glyph_at(shaped_glyph.glyph);
            if (glyph == nullptr)
            {
                continue;
            }
            const assets::sdf_glyph_metrics& metrics = glyph->metrics;
            if (metrics.size.x <= 0.0f || metrics.size.y <= 0.0f)
            {
                continue;
            }
            const float glyph_scale = m_font_size * shaped_glyph.scale;
            const core::math::vec2 pen{start + (shaped_glyph.pen + shaped_glyph.offset.x) * m_font_size,
                                       baseline + shaped_glyph.offset.y * m_font_size};
            glyph_quad quad{};
            quad.glyph = glyph;
            quad.min = pen + metrics.bearing * glyph_scale;
            quad.max = quad.min + metrics.size * glyph_scale;
            quad.left = start + shaped_glyph.pen * m_font_size;
            quad.right = quad.left + shaped_glyph.advance * m_font_size;
            quad.line = line;
            quad.baseline = baseline;
            m_glyphs.push_back(quad);
        }
    }
    std::vector<bool> right_to_left;
    right_to_left.reserve(shaped.lines.size());
    for (const assets::shaped_line& shaped_line : shaped.lines)
    {
        right_to_left.push_back(shaped_line.direction == assets::text_direction::right_to_left);
    }
    // A line cut for an ellipsis keeps its alignment in a block no wider than the cut: a right-to-left one moves
    // left with the block's right edge.
    if (m_ellipsis_width > 0.0f && widest > m_ellipsis_width)
    {
        for (glyph_quad& glyph : m_glyphs)
        {
            if (right_to_left[glyph.line])
            {
                const float shift = m_ellipsis_width - widest;
                glyph.min.x += shift;
                glyph.max.x += shift;
                glyph.left += shift;
                glyph.right += shift;
            }
        }
    }
    apply_ellipsis(right_to_left);

    // Glyphs rasterized for this text reach their page textures before
    // the quads are captured.
    for (font_asset* font : chain)
    {
        font->upload();
    }
    if (m_ellipsis_width > 0.0f)
    {
        widest = std::min(widest, m_ellipsis_width);
    }

    // Every line is one line height below the last; the block spans the
    // first line's ascent to the last line's descent.
    const float height =
        shaped.lines.empty() ? 0.0f : static_cast<float>(shaped.lines.size() - 1) * line_height + ascent - descent;
    m_rect.size = core::math::vec2{std::ceil(widest), std::ceil(height)};
}

void rendering_engine::ui::label::set_rich(bool rich)
{
    if (rich == m_rich)
    {
        return;
    }
    m_rich = rich;
    layout();
}

bool rendering_engine::ui::label::is_rich() const
{
    return m_rich;
}

void rendering_engine::ui::label::set_styled_fonts(std::shared_ptr<font_asset> bold,
                                                   std::shared_ptr<font_asset> italic,
                                                   std::shared_ptr<font_asset> bold_italic)
{
    if (bold == m_bold && italic == m_italic && bold_italic == m_bold_italic)
    {
        return;
    }
    m_bold = std::move(bold);
    m_italic = std::move(italic);
    m_bold_italic = std::move(bold_italic);
    if (m_rich)
    {
        layout();
    }
}

void rendering_engine::ui::label::set_icons(std::shared_ptr<const assets::icon_atlas> atlas,
                                            std::shared_ptr<texture_asset> texture)
{
    if (atlas == m_icon_atlas && texture == m_icon_texture)
    {
        return;
    }
    m_icon_atlas = std::move(atlas);
    m_icon_texture = std::move(texture);
    if (m_rich)
    {
        layout();
    }
}

void rendering_engine::ui::label::set_prompt_resolver(prompt_resolver prompts)
{
    m_prompts = std::move(prompts);
    refresh_prompts();
}

void rendering_engine::ui::label::refresh_prompts()
{
    if (m_rich && m_text.find("[action=") != std::string::npos)
    {
        layout();
    }
}

void rendering_engine::ui::label::set_point_scale(float scale)
{
    const float wanted = scale > 0.0f ? scale : 1.0f;
    if (wanted == m_point_scale)
    {
        return;
    }
    m_point_scale = wanted;
    if (m_rich)
    {
        layout();
    }
}

void rendering_engine::ui::label::set_ellipsis_width(float width)
{
    const float wanted = width > 0.0f ? width : 0.0f;
    if (wanted == m_ellipsis_width)
    {
        return;
    }
    m_ellipsis_width = wanted;
    layout();
}

float rendering_engine::ui::label::get_ellipsis_width() const
{
    return m_ellipsis_width;
}

rendering_engine::ui::label::run_font rendering_engine::ui::label::font_for(bool bold, bool italic) const
{
    run_font out;
    std::shared_ptr<font_asset> face;
    if (bold && italic)
    {
        face = m_bold_italic != nullptr ? m_bold_italic : (m_bold != nullptr ? m_bold : m_italic);
    }
    else if (bold)
    {
        face = m_bold;
    }
    else if (italic)
    {
        face = m_italic;
    }
    if (face == nullptr)
    {
        face = m_font;
    }
    // What the face is not, it is drawn as: thickened for bold, slanted for italic.
    out.synthetic_bold = bold && face != m_bold && face != m_bold_italic;
    out.synthetic_italic = italic && face != m_italic && face != m_bold_italic;
    out.font = face.get();
    if (out.font != nullptr)
    {
        out.chain.push_back(out.font);
        for (const std::shared_ptr<font_asset>& fallback :
             face == m_font ? m_fallbacks : std::vector<std::shared_ptr<font_asset>>(face->fallbacks()))
        {
            out.chain.push_back(fallback.get());
        }
    }
    return out;
}

core::math::vec2 rendering_engine::ui::label::layout_rich(float wrap_width, std::vector<glyph_quad>* out) const
{
    // How much a synthetic bold moves the outline out, in the field's range, and how far a synthetic italic
    // leans, in pixels across per pixel up.
    constexpr float synthetic_weight = 0.06f;
    constexpr float synthetic_slant = 0.2f;

    const assets::sdf_font& base = m_font->face();
    const std::vector<rich_run> runs = parse_markup(m_text, m_prompts);

    // The runs cut into pieces at line breaks and, to wrap, after each word's spaces.
    struct piece
    {
        const rich_run* run{nullptr};
        std::string text;
        bool line_break{false};
        float size{0.0f};
        run_font font;
        assets::shaped_line line;
        float width{0.0f};
        // The width of its trailing spaces, which may hang past the wrap width.
        float trailing{0.0f};
        const assets::icon_rect* icon{nullptr};
    };
    std::vector<piece> pieces;
    const auto shape = [](const run_font& font, std::string_view text)
    {
        std::vector<const assets::sdf_font*> faces;
        faces.reserve(font.chain.size());
        for (font_asset* face : font.chain)
        {
            faces.push_back(&face->face());
        }
        assets::shaped_text shaped = assets::shape_text(text, faces);
        return shaped.lines.empty() ? assets::shaped_line{} : std::move(shaped.lines.front());
    };
    for (const rich_run& run : runs)
    {
        piece common;
        common.run = &run;
        common.size = run.size ? std::max(*run.size * m_point_scale, 1.0f) : m_font_size;
        if (!run.icon.empty())
        {
            if (m_icon_atlas == nullptr)
            {
                continue;
            }
            const auto found = m_icon_atlas->icons.find(run.icon);
            if (found == m_icon_atlas->icons.end())
            {
                continue;
            }
            common.icon = &found->second;
            const float height = (base.ascent() - base.descent()) * common.size / base.base_size();
            common.width = height * found->second.width / found->second.height;
            pieces.push_back(common);
            continue;
        }
        common.font = font_for(run.bold, run.italic);
        if (common.font.font == nullptr)
        {
            continue;
        }
        std::size_t start = 0;
        while (start <= run.text.size())
        {
            std::size_t end = run.text.find('\n', start);
            const bool last = end == std::string::npos;
            end = last ? run.text.size() : end;
            const std::string_view segment = std::string_view{run.text}.substr(start, end - start);
            std::size_t word = 0;
            while (word < segment.size())
            {
                std::size_t next = segment.size();
                if (wrap_width > 0.0f)
                {
                    // A word and the spaces after it.
                    next = segment.find(' ', word);
                    next = next == std::string_view::npos ? segment.size() : segment.find_first_not_of(' ', next);
                    next = next == std::string_view::npos ? segment.size() : next;
                }
                piece part = common;
                part.text = std::string{segment.substr(word, next - word)};
                part.line = shape(part.font, part.text);
                part.width = part.line.width * part.size;
                if (wrap_width > 0.0f && part.text.back() == ' ')
                {
                    const std::size_t kept = part.text.find_last_not_of(' ');
                    const float inner = kept == std::string::npos
                                            ? 0.0f
                                            : shape(part.font, part.text.substr(0, kept + 1)).width * part.size;
                    part.trailing = part.width - inner;
                }
                pieces.push_back(std::move(part));
                word = next;
            }
            if (last)
            {
                break;
            }
            piece line_break = common;
            line_break.line_break = true;
            pieces.push_back(std::move(line_break));
            start = end + 1;
        }
    }

    // The pieces filled into lines.
    std::vector<std::vector<const piece*>> lines(1);
    float x = 0.0f;
    for (const piece& part : pieces)
    {
        if (part.line_break)
        {
            lines.emplace_back();
            x = 0.0f;
            continue;
        }
        if (wrap_width > 0.0f && !lines.back().empty() && x + part.width - part.trailing > wrap_width)
        {
            lines.emplace_back();
            x = 0.0f;
        }
        lines.back().push_back(&part);
        x += part.width;
    }

    // Each line as tall as its largest text, its baseline on a whole pixel.
    const float to_pixels = 1.0f / base.base_size();
    float top = 0.0f;
    float widest = 0.0f;
    float bottom = 0.0f;
    for (std::size_t line = 0; line < lines.size(); ++line)
    {
        float ascent = base.ascent() * m_font_size * to_pixels;
        float descent = base.descent() * m_font_size * to_pixels;
        float line_height = base.line_height() * m_font_size * to_pixels;
        if (!lines[line].empty())
        {
            ascent = 0.0f;
            descent = 0.0f;
            line_height = 0.0f;
        }
        for (const piece* part : lines[line])
        {
            ascent = std::max(ascent, base.ascent() * part->size * to_pixels);
            descent = std::min(descent, base.descent() * part->size * to_pixels);
            line_height = std::max(line_height, base.line_height() * part->size * to_pixels);
        }
        const float baseline = std::round(top + ascent);
        float pen_x = 0.0f;
        for (const piece* part : lines[line])
        {
            if (part->icon != nullptr)
            {
                if (out != nullptr && m_icon_texture != nullptr && m_icon_texture->width > 0 &&
                    m_icon_texture->height > 0)
                {
                    const float height = (base.ascent() - base.descent()) * part->size * to_pixels;
                    glyph_quad quad{};
                    quad.min = core::math::vec2{pen_x, baseline - base.ascent() * part->size * to_pixels};
                    quad.max = quad.min + core::math::vec2{part->width, height};
                    quad.left = pen_x;
                    quad.right = pen_x + part->width;
                    quad.line = line;
                    quad.baseline = baseline;
                    quad.icon = m_icon_texture->texture;
                    const core::math::vec2 texels{static_cast<float>(m_icon_texture->width),
                                                  static_cast<float>(m_icon_texture->height)};
                    quad.uv_min = core::math::vec2{part->icon->x, part->icon->y} / texels;
                    quad.uv_max =
                        core::math::vec2{part->icon->x + part->icon->width, part->icon->y + part->icon->height} /
                        texels;
                    out->push_back(quad);
                }
                pen_x += part->width;
                continue;
            }
            if (out != nullptr)
            {
                for (const assets::shaped_glyph& shaped_glyph : part->line.glyphs)
                {
                    font_asset& font = *part->font.chain[shaped_glyph.face];
                    const font_glyph* glyph = font.glyph_at(shaped_glyph.glyph);
                    if (glyph == nullptr || glyph->metrics.size.x <= 0.0f || glyph->metrics.size.y <= 0.0f)
                    {
                        continue;
                    }
                    const float glyph_scale = part->size * shaped_glyph.scale;
                    const core::math::vec2 pen{pen_x + (shaped_glyph.pen + shaped_glyph.offset.x) * part->size,
                                               baseline + shaped_glyph.offset.y * part->size};
                    glyph_quad quad{};
                    quad.glyph = glyph;
                    quad.min = pen + glyph->metrics.bearing * glyph_scale;
                    quad.max = quad.min + glyph->metrics.size * glyph_scale;
                    quad.left = pen_x + shaped_glyph.pen * part->size;
                    quad.right = quad.left + shaped_glyph.advance * part->size;
                    quad.line = line;
                    quad.baseline = baseline;
                    quad.color = part->run->color;
                    quad.weight = part->font.synthetic_bold ? synthetic_weight : 0.0f;
                    if (part->font.synthetic_italic)
                    {
                        // Leaning about the baseline: each edge moves by its height above it.
                        const float shift = synthetic_slant * (baseline - quad.max.y);
                        quad.min.x += shift;
                        quad.max.x += shift;
                        quad.skew = synthetic_slant * (quad.max.y - quad.min.y);
                    }
                    out->push_back(quad);
                }
            }
            pen_x += part->width;
        }
        // Trailing spaces hang past the line's end.
        float width = pen_x;
        if (!lines[line].empty())
        {
            width -= lines[line].back()->trailing;
        }
        widest = std::max(widest, width);
        bottom = top + ascent - descent;
        top += line_height;
    }
    return core::math::vec2{std::ceil(widest), std::ceil(bottom)};
}

void rendering_engine::ui::label::apply_ellipsis(const std::vector<bool>& right_to_left)
{
    if (!(m_ellipsis_width > 0.0f) || m_font == nullptr)
    {
        return;
    }
    // The ellipsis character where the font has it, three full stops where it does not.
    std::vector<font_asset*> chain{m_font.get()};
    for (const std::shared_ptr<font_asset>& fallback : m_fallbacks)
    {
        chain.push_back(fallback.get());
    }
    const std::vector<const assets::sdf_font*> faces = faces_of(*m_font, m_fallbacks);
    assets::shaped_text ellipsis = assets::shape_text("\xE2\x80\xA6", faces);
    if (ellipsis.first_missing || ellipsis.lines.empty())
    {
        ellipsis = assets::shape_text("...", faces);
    }
    if (ellipsis.lines.empty())
    {
        return;
    }
    const assets::shaped_line& dots = ellipsis.lines.front();
    const float dots_width = dots.width * m_font_size;

    for (std::size_t line = 0; line < right_to_left.size(); ++line)
    {
        std::vector<std::size_t> members;
        for (std::size_t index = 0; index < m_glyphs.size(); ++index)
        {
            if (m_glyphs[index].line == line)
            {
                members.push_back(index);
            }
        }
        if (members.empty())
        {
            continue;
        }
        const bool backwards = right_to_left[line];
        // The line's pieces from its start: left to right, or right to left from the block's right edge.
        std::sort(members.begin(),
                  members.end(),
                  [this, backwards](std::size_t a, std::size_t b)
                  { return backwards ? m_glyphs[a].left > m_glyphs[b].left : m_glyphs[a].left < m_glyphs[b].left; });
        std::vector<float> ends;
        ends.reserve(members.size());
        for (const std::size_t index : members)
        {
            ends.push_back(backwards ? m_ellipsis_width - m_glyphs[index].left : m_glyphs[index].right);
        }
        const std::size_t kept = ellipsis_keep(ends, m_ellipsis_width, dots_width);
        if (kept == members.size())
        {
            continue;
        }
        const glyph_quad last = kept > 0 ? m_glyphs[members[kept - 1]] : m_glyphs[members.front()];
        const float baseline = last.baseline;
        // Where the ellipsis starts: after the last piece kept.
        const float start = kept > 0 ? (backwards ? last.left - dots_width : last.right)
                                     : (backwards ? m_ellipsis_width - dots_width : 0.0f);
        std::vector<bool> drop(m_glyphs.size(), false);
        for (std::size_t index = kept; index < members.size(); ++index)
        {
            drop[members[index]] = true;
        }
        std::vector<glyph_quad> remaining;
        for (std::size_t index = 0; index < m_glyphs.size(); ++index)
        {
            if (!drop[index])
            {
                remaining.push_back(m_glyphs[index]);
            }
        }
        m_glyphs = std::move(remaining);
        for (const assets::shaped_glyph& shaped_glyph : dots.glyphs)
        {
            const font_glyph* glyph = chain[shaped_glyph.face]->glyph_at(shaped_glyph.glyph);
            if (glyph == nullptr || glyph->metrics.size.x <= 0.0f || glyph->metrics.size.y <= 0.0f)
            {
                continue;
            }
            const float glyph_scale = m_font_size * shaped_glyph.scale;
            const core::math::vec2 pen{start + (shaped_glyph.pen + shaped_glyph.offset.x) * m_font_size,
                                       baseline + shaped_glyph.offset.y * m_font_size};
            glyph_quad quad{};
            quad.glyph = glyph;
            quad.min = pen + glyph->metrics.bearing * glyph_scale;
            quad.max = quad.min + glyph->metrics.size * glyph_scale;
            quad.left = start + shaped_glyph.pen * m_font_size;
            quad.right = quad.left + shaped_glyph.advance * m_font_size;
            quad.line = line;
            quad.baseline = baseline;
            quad.color = last.glyph != nullptr ? last.color : std::nullopt;
            m_glyphs.push_back(quad);
        }
    }
}

void rendering_engine::ui::label::refresh()
{
    if (m_font != nullptr && m_font->fallback_revision() != m_fallback_revision)
    {
        layout();
    }
}

rendering_engine::ui_element_data rendering_engine::ui::label::capture_quads()
{
    if (m_font == nullptr)
    {
        return m_batch.capture();
    }
    if (m_dirty)
    {
        m_batch.clear();
        // The pivot's place in the block, snapped so the baseline keeps
        // its whole-pixel offset from the (shader-snapped) pivot.
        const core::math::vec2 origin{std::round(m_rect.pivot.x * m_rect.size.x),
                                      std::round(m_rect.pivot.y * m_rect.size.y)};
        // A text gradient runs across the box the glyphs cover.
        core::math::vec2 text_min{0.0f, 0.0f};
        core::math::vec2 text_max{0.0f, 0.0f};
        if (m_text_gradient && !m_glyphs.empty())
        {
            text_min = m_glyphs.front().min;
            text_max = m_glyphs.front().max;
            for (const glyph_quad& glyph : m_glyphs)
            {
                text_min = core::math::vec2{std::min(text_min.x, glyph.min.x), std::min(text_min.y, glyph.min.y)};
                text_max = core::math::vec2{std::max(text_max.x, glyph.max.x), std::max(text_max.y, glyph.max.y)};
            }
        }
        const core::math::vec2 text_center = (text_min + text_max) * 0.5f;
        const core::math::vec2 text_half = (text_max - text_min) * 0.5f;
        // The shadows, then the outline, under the glyphs: each layer's first quad of a page starts a group of its
        // own, so a layer draws over the one before it whatever pages its glyphs are on.
        const bool outlined = m_outline_width > 0.0f && m_outline_color.a > 0;
        const bool layered = outlined || !m_text_shadows.empty();
        const float spread = m_font->face().spread();
        std::vector<gpu::texture> layer_pages;
        const auto add_layer_quad = [&](gpu::texture texture, const sprite_quad& quad)
        {
            const bool first = std::find(layer_pages.begin(), layer_pages.end(), texture) == layer_pages.end();
            if (first)
            {
                layer_pages.push_back(texture);
            }
            m_batch.add(texture, quad, layered && first);
        };
        const auto add_effect = [&](const core::math::vec2& offset, const assets::color& color, float widen, float blur)
        {
            layer_pages.clear();
            assets::color faded = color;
            faded.a = static_cast<std::uint8_t>((static_cast<unsigned>(color.a) * m_color.a + 127) / 255);
            for (const glyph_quad& glyph : m_glyphs)
            {
                if (glyph.glyph == nullptr)
                {
                    continue;
                }
                sprite_quad quad{};
                quad.pivot_anchor = m_rect.anchor_min;
                quad.pivot_offset = m_rect.position;
                quad.corner_min_offset = glyph.min - origin + offset;
                quad.corner_max_offset = glyph.max - origin + offset;
                quad.rotation = m_rect.rotation;
                quad.skew = glyph.skew;
                quad.uv_min = glyph.glyph->uv_min;
                quad.uv_max = glyph.glyph->uv_max;
                quad.color = faded;
                quad.border_width = glyph.weight;
                quad.gradient = text_effect_parameters(spread, widen, blur);
                add_layer_quad(glyph.glyph->texture, quad);
            }
        };
        for (auto shadow = m_text_shadows.rbegin(); shadow != m_text_shadows.rend(); ++shadow)
        {
            if (shadow->color.a > 0)
            {
                add_effect(core::math::vec2{shadow->offset_x, shadow->offset_y},
                           shadow->color,
                           outlined ? m_outline_width : 0.0f,
                           shadow->blur);
            }
        }
        if (outlined)
        {
            add_effect(core::math::vec2{0.0f, 0.0f}, m_outline_color, m_outline_width, 0.0f);
        }
        layer_pages.clear();
        for (const glyph_quad& glyph : m_glyphs)
        {
            sprite_quad quad{};
            quad.pivot_anchor = m_rect.anchor_min;
            quad.pivot_offset = m_rect.position;
            quad.corner_min_offset = glyph.min - origin;
            quad.corner_max_offset = glyph.max - origin;
            quad.rotation = m_rect.rotation;
            quad.skew = glyph.skew;
            if (glyph.glyph != nullptr)
            {
                quad.uv_min = glyph.glyph->uv_min;
                quad.uv_max = glyph.glyph->uv_max;
                // A run's own colour takes the label's opacity.
                quad.color = glyph.color ? *glyph.color : m_color;
                if (glyph.color)
                {
                    quad.color.a =
                        static_cast<std::uint8_t>((static_cast<unsigned>(glyph.color->a) * m_color.a + 127) / 255);
                }
                quad.border_width = glyph.weight;
                if (m_text_gradient && !glyph.color)
                {
                    const std::array<core::math::vec2, 4> corners{glyph.min,
                                                                  core::math::vec2{glyph.max.x, glyph.min.y},
                                                                  glyph.max,
                                                                  core::math::vec2{glyph.min.x, glyph.max.y}};
                    for (std::size_t index = 0; index < corners.size(); ++index)
                    {
                        assets::color color = sample_gradient(
                            *m_text_gradient,
                            gradient_coordinate(*m_text_gradient, corners[index] - text_center, text_half));
                        color.a = static_cast<std::uint8_t>((static_cast<unsigned>(color.a) * m_color.a + 127) / 255);
                        quad.corner_color[index] = color;
                    }
                    quad.corner_colors = true;
                }
                add_layer_quad(glyph.glyph->texture, quad);
                continue;
            }
            // An icon: its texture drawn as an image, at the label's opacity.
            quad.uv_min = glyph.uv_min;
            quad.uv_max = glyph.uv_max;
            quad.color = assets::color{255, 255, 255, m_color.a};
            quad.border_color = assets::color{0, 0, 0, 255};
            m_batch.add(glyph.icon, quad);
        }
        m_dirty = false;
    }
    return m_batch.capture();
}

std::unique_ptr<rendering_engine::ui::label> rendering_engine::ui::label::create(std::shared_ptr<font_asset> font,
                                                                                 ui_material* mat,
                                                                                 float font_size,
                                                                                 const std::string& text)
{
    return std::make_unique<label>(std::move(font), mat, font_size, text);
}
