// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/font_asset.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    font_asset::font_asset(gpu::device& device, const std::string& filename) : m_device{&device}, m_face{filename} {}

    font_asset::~font_asset()
    {
        // The engine releases every asset handle (the cache and the text
        // holding these handles) before it destroys the device.
        for (const gpu::texture page : m_pages)
        {
            if (page.valid())
            {
                m_device->destroy(page);
            }
        }
    }

    const font_glyph* font_asset::glyph(char32_t codepoint)
    {
        const std::uint32_t index = m_face.glyph_index(codepoint);
        return index != 0 ? glyph_at(index) : nullptr;
    }

    void font_asset::set_fallbacks(std::vector<std::shared_ptr<font_asset>> fallbacks)
    {
        std::erase_if(fallbacks,
                      [this](const std::shared_ptr<font_asset>& fallback)
                      { return fallback == nullptr || fallback.get() == this; });
        m_fallbacks = std::move(fallbacks);
        ++m_fallback_revision;
    }

    const font_glyph* font_asset::glyph_at(std::uint32_t index)
    {
        if (const auto it = m_glyphs.find(index); it != m_glyphs.end())
        {
            return &it->second;
        }
        if (m_missing.contains(index))
        {
            return nullptr;
        }

        const std::optional<assets::sdf_glyph> field = m_face.rasterize_glyph(index);
        if (!field)
        {
            m_missing.insert(index);
            return nullptr;
        }
        const assets::glyph_cache_entry* entry =
            m_cache.insert(index, field->width, field->height, field->distances.data());
        if (entry == nullptr)
        {
            if (!m_reported_full)
            {
                LOG_WRN("font '%s': no room left in its %zu glyph pages for glyph %u; such glyphs are not drawn",
                        m_face.filename().c_str(),
                        m_cache.page_count(),
                        static_cast<unsigned>(index));
                m_reported_full = true;
            }
            m_missing.insert(index);
            return nullptr;
        }

        font_glyph result{};
        result.metrics = field->metrics;
        result.uv_min = entry->uv_min;
        result.uv_max = entry->uv_max;
        if (entry->width != 0 && entry->height != 0)
        {
            // The page's texture is created by the next upload(); its handle
            // is filled in then.
            result.texture = entry->page < m_pages.size() ? m_pages[entry->page] : gpu::texture{};
        }
        return &m_glyphs.emplace(index, result).first->second;
    }

    float font_asset::kerning(char32_t left, char32_t right)
    {
        const std::uint64_t key = (static_cast<std::uint64_t>(left) << 32) | static_cast<std::uint64_t>(right);
        if (const auto it = m_kerning.find(key); it != m_kerning.end())
        {
            return it->second;
        }
        const float advance = m_face.kerning(left, right);
        m_kerning.emplace(key, advance);
        return advance;
    }

    void font_asset::upload()
    {
        const std::uint32_t extent = m_cache.page_extent();
        const std::size_t first_new_page = m_pages.size();
        bool created = false;
        while (m_pages.size() < m_cache.page_count())
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d2;
            descriptor.format = gpu::texture_format::r8_unorm;
            descriptor.width = extent;
            descriptor.height = extent;
            descriptor.mipmaps = false;
            descriptor.min_filter = gpu::filter_mode::linear;
            descriptor.mag_filter = gpu::filter_mode::linear;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            const gpu::texture page = m_device->create_texture(descriptor);
            // A texture is written whole before it is first sampled.
            const std::vector<std::uint8_t>& pixels = m_cache.page_pixels(m_pages.size());
            m_device->write_texture(page, pixels.data(), pixels.size());
            m_pages.push_back(page);
            created = true;
        }
        if (created)
        {
            // Glyphs packed into a page before its texture existed get its handle.
            for (auto& [index, glyph] : m_glyphs)
            {
                const assets::glyph_cache_entry* entry = m_cache.find(index);
                if (entry != nullptr && entry->width != 0 && entry->height != 0 && !glyph.texture.valid())
                {
                    glyph.texture = m_pages[entry->page];
                }
            }
        }

        std::vector<std::uint8_t> rows;
        for (const assets::glyph_cache_region& region : m_cache.take_dirty())
        {
            if (region.page >= first_new_page)
            {
                // Created above, and written whole there.
                continue;
            }
            const std::vector<std::uint8_t>& pixels = m_cache.page_pixels(region.page);
            rows.resize(static_cast<std::size_t>(region.width) * region.height);
            for (std::uint32_t row = 0; row < region.height; ++row)
            {
                const std::uint8_t* source =
                    pixels.data() + static_cast<std::size_t>(region.y + row) * extent + region.x;
                std::copy(source, source + region.width, rows.data() + static_cast<std::size_t>(row) * region.width);
            }
            gpu::texture_write_region target{};
            target.x = region.x;
            target.y = region.y;
            target.width = region.width;
            target.height = region.height;
            if (!m_device->write_texture_region(m_pages[region.page], target, rows.data(), rows.size()))
            {
                LOG_ERR("font '%s': could not upload glyphs to page %u", m_face.filename().c_str(), region.page);
            }
        }
    }
} // namespace rendering_engine
