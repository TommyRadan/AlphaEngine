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

    // The font, then its fallbacks: the chain the text is shaped with,
    // held while the quads use its glyphs.
    m_fallbacks = m_font->fallbacks();
    m_fallback_revision = m_font->fallback_revision();
    std::vector<font_asset*> chain{m_font.get()};
    for (const std::shared_ptr<font_asset>& fallback : m_fallbacks)
    {
        chain.push_back(fallback.get());
    }
    std::vector<const assets::sdf_font*> faces;
    faces.reserve(chain.size());
    for (const font_asset* font : chain)
    {
        faces.push_back(&font->face());
    }
    const assets::shaped_text shaped = assets::shape_text(m_text, faces);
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
