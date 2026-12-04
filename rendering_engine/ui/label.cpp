// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/label.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/resources/font_asset.hpp>

namespace
{
    constexpr char32_t replacement_character = 0xFFFD;

    // Decodes the UTF-8 sequence starting at text[index] and advances
    // @p index past it. A malformed, truncated, overlong or surrogate
    // sequence decodes to U+FFFD, the replacement character (drawn when the
    // face has it, skipped otherwise), and consumes only its lead byte, so decoding resynchronises on the
    // next one.
    char32_t next_codepoint(const std::string& text, std::size_t& index)
    {
        const auto lead = static_cast<unsigned char>(text[index]);
        if (lead < 0x80)
        {
            ++index;
            return lead;
        }

        std::size_t length = 0;
        char32_t codepoint = 0;
        char32_t smallest = 0;
        if ((lead & 0xE0) == 0xC0)
        {
            length = 2;
            codepoint = lead & 0x1Fu;
            smallest = 0x80;
        }
        else if ((lead & 0xF0) == 0xE0)
        {
            length = 3;
            codepoint = lead & 0x0Fu;
            smallest = 0x800;
        }
        else if ((lead & 0xF8) == 0xF0)
        {
            length = 4;
            codepoint = lead & 0x07u;
            smallest = 0x10000;
        }
        else
        {
            ++index;
            return replacement_character;
        }

        if (text.size() - index < length)
        {
            ++index;
            return replacement_character;
        }
        for (std::size_t k = 1; k < length; ++k)
        {
            const auto continuation = static_cast<unsigned char>(text[index + k]);
            if ((continuation & 0xC0) != 0x80)
            {
                ++index;
                return replacement_character;
            }
            codepoint = (codepoint << 6) | (continuation & 0x3Fu);
        }
        if (codepoint < smallest || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF))
        {
            ++index;
            return replacement_character;
        }
        index += length;
        return codepoint;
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

void rendering_engine::ui::label::layout()
{
    m_glyphs.clear();
    m_dirty = true;
    changed();
    if (m_font == nullptr)
    {
        m_rect.size = core::math::vec2{0.0f, 0.0f};
        return;
    }

    // The face's metrics are at its base size; everything is scaled to
    // the label's.
    const assets::sdf_font& face = m_font->face();
    const float scale = m_font_size / face.base_size();
    const float ascent = face.ascent() * scale;
    const float descent = face.descent() * scale;
    const float line_height = face.line_height() * scale;

    float widest = 0.0f;
    float pen = 0.0f;
    std::size_t line = 0;
    char32_t previous = 0;
    for (std::size_t index = 0; index < m_text.size();)
    {
        const char32_t codepoint = next_codepoint(m_text, index);
        if (codepoint == U'\n')
        {
            widest = std::max(widest, pen);
            pen = 0.0f;
            ++line;
            previous = 0;
            continue;
        }
        if (codepoint == U'\r')
        {
            continue;
        }

        const font_glyph* glyph = m_font->glyph(codepoint);
        if (glyph == nullptr)
        {
            if (!m_warned_missing_glyph)
            {
                LOG_WRN("label: font has no glyph for U+%04X in \"%s\"; skipping it",
                        static_cast<unsigned>(codepoint),
                        m_text.c_str());
                m_warned_missing_glyph = true;
            }
            previous = 0;
            continue;
        }

        if (previous != 0)
        {
            pen += m_font->kerning(previous, codepoint) * scale;
        }
        const assets::sdf_glyph_metrics& metrics = glyph->metrics;
        if (metrics.size.x > 0.0f && metrics.size.y > 0.0f)
        {
            // The baseline sits on a whole pixel, so every line's text
            // lands the same way on the pixel grid.
            const float baseline = std::round(ascent + static_cast<float>(line) * line_height);
            glyph_quad quad{};
            quad.glyph = glyph;
            quad.min = core::math::vec2{pen + metrics.bearing.x * scale, baseline + metrics.bearing.y * scale};
            quad.max = quad.min + metrics.size * scale;
            m_glyphs.push_back(quad);
        }
        pen += metrics.advance * scale;
        previous = codepoint;
    }
    widest = std::max(widest, pen);

    // Glyphs rasterized for this text reach their page textures before
    // the quads are captured.
    m_font->upload();

    // Every line is one line height below the last; the block spans the
    // first line's ascent to the last line's descent.
    const float height = m_text.empty() ? 0.0f : static_cast<float>(line) * line_height + ascent - descent;
    m_rect.size = core::math::vec2{std::ceil(widest), std::ceil(height)};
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
