// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/label.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include <assets/text_shaping.hpp>
#include <core/log.hpp>
#include <rendering_engine/resources/font_asset.hpp>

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
            m_glyphs.push_back(quad);
        }
    }

    // Glyphs rasterized for this text reach their page textures before
    // the quads are captured.
    for (font_asset* font : chain)
    {
        font->upload();
    }

    // Every line is one line height below the last; the block spans the
    // first line's ascent to the last line's descent.
    const float height =
        shaped.lines.empty() ? 0.0f : static_cast<float>(shaped.lines.size() - 1) * line_height + ascent - descent;
    m_rect.size = core::math::vec2{std::ceil(widest), std::ceil(height)};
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
        for (const glyph_quad& glyph : m_glyphs)
        {
            sprite_quad quad{};
            quad.pivot_anchor = m_rect.anchor_min;
            quad.pivot_offset = m_rect.position;
            quad.corner_min_offset = glyph.min - origin;
            quad.corner_max_offset = glyph.max - origin;
            quad.rotation = m_rect.rotation;
            quad.uv_min = glyph.glyph->uv_min;
            quad.uv_max = glyph.glyph->uv_max;
            quad.color = m_color;
            m_batch.add(glyph.glyph->texture, quad);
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
