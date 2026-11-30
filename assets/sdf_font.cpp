// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The stb_truetype implementation lives in this translation unit only.
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.hpp>

#include <assets/sdf_font.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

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
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info{};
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

std::optional<assets::sdf_glyph> assets::sdf_font::rasterize(char32_t codepoint) const
{
    if (!has_glyph(codepoint))
    {
        return std::nullopt;
    }
    const int glyph_index = stbtt_FindGlyphIndex(&m_face->info, static_cast<int>(codepoint));

    sdf_glyph glyph{};
    int advance = 0;
    int left_side_bearing = 0;
    stbtt_GetGlyphHMetrics(&m_face->info, glyph_index, &advance, &left_side_bearing);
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
                                             glyph_index,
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
