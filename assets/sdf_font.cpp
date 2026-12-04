// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The stb_truetype implementation lives in this translation unit only.
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.hpp>

#include <assets/sdf_font.hpp>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <hb.h>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    // The value a field holds on the outline.
    constexpr unsigned char on_edge_value = 128;
} // namespace

struct assets::sdf_font::face
{
    face() = default;
    face(const face&) = delete;
    face& operator=(const face&) = delete;
    face(face&&) = delete;
    face& operator=(face&&) = delete;

    ~face()
    {
        // HarfBuzz reads the bytes in place, so its objects go first.
        hb_font_destroy(font);
        hb_face_destroy(shaper_face);
        hb_blob_destroy(blob);
    }

    std::vector<unsigned char> bytes;
    stbtt_fontinfo info{};
    hb_blob_t* blob{nullptr};
    hb_face_t* shaper_face{nullptr};
    hb_font_t* font{nullptr};
    // Pixels at the base size per font unit, HarfBuzz's scale being the
    // face's units per em.
    float units_to_pixels{0.0f};
};

assets::sdf_font::sdf_font(const std::string& filename, float base_size, float spread)
    : m_face{std::make_unique<face>()}, m_filename{filename}, m_base_size{base_size}, m_spread{spread}
{
    // Negated, so a NaN is rejected too.
    if (!(base_size > 0.0f) || !(spread > 0.0f))
    {
        LOG_ERR("Could not load font (%s): invalid base size %g or spread %g",
                filename.c_str(),
                static_cast<double>(base_size),
                static_cast<double>(spread));
        throw std::runtime_error{"Could not load font (" + filename + ")"};
    }

    // The file comes through the virtual filesystem: a relative name is
    // looked up in the mounted content root.
    std::vector<std::byte> bytes;
    std::string error;
    if (!core::default_vfs().read_file(core::os::utf8_path(filename), bytes, &error))
    {
        LOG_ERR("Could not open font (%s): %s", filename.c_str(), error.c_str());
        throw std::runtime_error{"Could not open font (" + filename + ")"};
    }
    if (bytes.empty())
    {
        LOG_ERR("Could not read font (%s): empty file", filename.c_str());
        throw std::runtime_error{"Could not read font (" + filename + ")"};
    }

    // stb_truetype reads the face in place, from its own unsigned copy of
    // the bytes that lives as long as the font.
    m_face->bytes.resize(bytes.size());
    std::memcpy(m_face->bytes.data(), bytes.data(), bytes.size());
    const int offset = stbtt_GetFontOffsetForIndex(m_face->bytes.data(), 0);
    if (offset < 0 || stbtt_InitFont(&m_face->info, m_face->bytes.data(), offset) == 0)
    {
        LOG_ERR("Could not parse font (%s): not a TrueType/OpenType font", filename.c_str());
        throw std::runtime_error{"Could not parse font (" + filename + ")"};
    }

    m_scale = stbtt_ScaleForPixelHeight(&m_face->info, base_size);

    // HarfBuzz shapes with the same bytes, at its default scale of one
    // unit per font unit, which m_scale turns into pixels.
    m_face->blob = hb_blob_create(reinterpret_cast<const char*>(m_face->bytes.data()),
                                  static_cast<unsigned int>(m_face->bytes.size()),
                                  HB_MEMORY_MODE_READONLY,
                                  nullptr,
                                  nullptr);
    m_face->shaper_face = hb_face_create(m_face->blob, 0);
    m_face->font = hb_font_create(m_face->shaper_face);
    m_face->units_to_pixels = m_scale;
    m_em_size = static_cast<float>(hb_face_get_upem(m_face->shaper_face)) * m_scale;
    int ascent = 0;
    int descent = 0;
    int line_gap = 0;
    stbtt_GetFontVMetrics(&m_face->info, &ascent, &descent, &line_gap);
    m_ascent = static_cast<float>(ascent) * m_scale;
    m_descent = static_cast<float>(descent) * m_scale;
    m_line_height = static_cast<float>(ascent - descent + line_gap) * m_scale;

    LOG_INF("Loaded font \"%s\": distance fields at %g px, spread %g px",
            filename.c_str(),
            static_cast<double>(base_size),
            static_cast<double>(spread));
}

assets::sdf_font::~sdf_font() = default;
assets::sdf_font::sdf_font(sdf_font&&) noexcept = default;
assets::sdf_font& assets::sdf_font::operator=(sdf_font&&) noexcept = default;

bool assets::sdf_font::has_glyph(char32_t codepoint) const
{
    return codepoint <= 0x10FFFF && stbtt_FindGlyphIndex(&m_face->info, static_cast<int>(codepoint)) != 0;
}

std::uint32_t assets::sdf_font::glyph_index(char32_t codepoint) const
{
    if (codepoint > 0x10FFFF)
    {
        return 0;
    }
    return static_cast<std::uint32_t>(stbtt_FindGlyphIndex(&m_face->info, static_cast<int>(codepoint)));
}

std::optional<assets::sdf_glyph> assets::sdf_font::rasterize(char32_t codepoint) const
{
    const std::uint32_t index = glyph_index(codepoint);
    if (index == 0)
    {
        return std::nullopt;
    }
    return rasterize_glyph(index);
}

std::vector<assets::sdf_shaped_glyph> assets::sdf_font::shape(
    const std::u32string& text, std::size_t begin, std::size_t end, bool right_to_left, std::uint32_t script) const
{
    std::vector<sdf_shaped_glyph> out;
    if (begin >= end || end > text.size())
    {
        return out;
    }
    hb_buffer_t* buffer = hb_buffer_create();
    hb_buffer_add_utf32(buffer,
                        reinterpret_cast<const std::uint32_t*>(text.data()),
                        static_cast<int>(text.size()),
                        static_cast<unsigned int>(begin),
                        static_cast<int>(end - begin));
    hb_buffer_set_direction(buffer, right_to_left ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    if (script != 0)
    {
        hb_buffer_set_script(buffer, static_cast<hb_script_t>(script));
    }
    hb_buffer_guess_segment_properties(buffer);
    hb_shape(m_face->font, buffer, nullptr, 0);

    unsigned int count = 0;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);
    out.reserve(count);
    const float scale = m_face->units_to_pixels;
    for (unsigned int index = 0; index < count; ++index)
    {
        sdf_shaped_glyph glyph{};
        glyph.glyph = infos[index].codepoint;
        glyph.cluster = infos[index].cluster;
        glyph.advance = static_cast<float>(positions[index].x_advance) * scale;
        // HarfBuzz's y grows up; the UI's grows down.
        glyph.offset = core::math::vec2{static_cast<float>(positions[index].x_offset) * scale,
                                        -static_cast<float>(positions[index].y_offset) * scale};
        out.push_back(glyph);
    }
    hb_buffer_destroy(buffer);
    return out;
}

std::optional<assets::sdf_glyph> assets::sdf_font::rasterize_glyph(std::uint32_t index) const
{
    if (index == 0 || index >= static_cast<std::uint32_t>(m_face->info.numGlyphs))
    {
        return std::nullopt;
    }

    sdf_glyph glyph{};
    int advance = 0;
    int left_side_bearing = 0;
    stbtt_GetGlyphHMetrics(&m_face->info, static_cast<int>(index), &advance, &left_side_bearing);
    glyph.metrics.advance = static_cast<float>(advance) * m_scale;

    // The padding is the spread rounded up to whole texels, and a texel
    // changes by on_edge_value / spread per pixel of distance, so the field
    // reaches 0 and 255 a spread away from the outline.
    const int padding = static_cast<int>(std::ceil(m_spread));
    const float pixel_dist_scale = static_cast<float>(on_edge_value) / m_spread;
    int width = 0;
    int height = 0;
    int x_offset = 0;
    int y_offset = 0;
    unsigned char* field = stbtt_GetGlyphSDF(&m_face->info,
                                             m_scale,
                                             static_cast<int>(index),
                                             padding,
                                             on_edge_value,
                                             pixel_dist_scale,
                                             &width,
                                             &height,
                                             &x_offset,
                                             &y_offset);
    if (field == nullptr || width <= 0 || height <= 0)
    {
        // A glyph with no outline (the space): it only advances.
        if (field != nullptr)
        {
            stbtt_FreeSDF(field, nullptr);
        }
        return glyph;
    }

    glyph.width = static_cast<std::uint32_t>(width);
    glyph.height = static_cast<std::uint32_t>(height);
    glyph.metrics.bearing = core::math::vec2{static_cast<float>(x_offset), static_cast<float>(y_offset)};
    glyph.metrics.size = core::math::vec2{static_cast<float>(width), static_cast<float>(height)};
    glyph.distances.assign(field, field + static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    stbtt_FreeSDF(field, nullptr);
    return glyph;
}

float assets::sdf_font::kerning(char32_t left, char32_t right) const
{
    if (left > 0x10FFFF || right > 0x10FFFF)
    {
        return 0.0f;
    }
    const int advance = stbtt_GetCodepointKernAdvance(&m_face->info, static_cast<int>(left), static_cast<int>(right));
    return static_cast<float>(advance) * m_scale;
}

float assets::sdf_font::base_size() const noexcept
{
    return m_base_size;
}

float assets::sdf_font::em_size() const noexcept
{
    return m_em_size;
}

float assets::sdf_font::spread() const noexcept
{
    return m_spread;
}

float assets::sdf_font::ascent() const noexcept
{
    return m_ascent;
}

float assets::sdf_font::descent() const noexcept
{
    return m_descent;
}

float assets::sdf_font::line_height() const noexcept
{
    return m_line_height;
}

const std::string& assets::sdf_font::filename() const noexcept
{
    return m_filename;
}
