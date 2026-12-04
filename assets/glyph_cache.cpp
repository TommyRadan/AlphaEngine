// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/glyph_cache.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace assets
{
    glyph_cache::glyph_cache(std::uint32_t page_extent, std::uint32_t max_pages, std::uint32_t padding)
        : m_page_extent{std::max<std::uint32_t>(page_extent, 1)}, m_max_pages{std::max<std::uint32_t>(max_pages, 1)},
          m_padding{padding}
    {
    }

    const glyph_cache_entry* glyph_cache::find(std::uint32_t key) const
    {
        const auto it = m_entries.find(key);
        return it == m_entries.end() ? nullptr : &it->second;
    }

    std::optional<std::pair<std::uint32_t, std::uint32_t>>
    glyph_cache::place(page& target, std::uint32_t width, std::uint32_t height) const
    {
        // Every box keeps m_padding texels to its right and below it; the
        // first shelf and the first column start m_padding in, so the
        // page's edges are kept clear too.
        const std::uint64_t padded_width = std::uint64_t{width} + m_padding;
        const std::uint64_t padded_height = std::uint64_t{height} + m_padding;

        shelf* best = nullptr;
        for (shelf& candidate : target.shelves)
        {
            if (padded_height <= candidate.height && candidate.x + padded_width <= m_page_extent &&
                (best == nullptr || candidate.height < best->height))
            {
                best = &candidate;
            }
        }
        if (best == nullptr)
        {
            if (target.next_shelf_y + padded_height > m_page_extent || m_padding + padded_width > m_page_extent)
            {
                return std::nullopt;
            }
            shelf opened{};
            opened.y = target.next_shelf_y;
            opened.height = static_cast<std::uint32_t>(padded_height);
            opened.x = m_padding;
            target.next_shelf_y += opened.height;
            target.shelves.push_back(opened);
            best = &target.shelves.back();
        }

        const std::pair<std::uint32_t, std::uint32_t> origin{best->x, best->y};
        best->x += static_cast<std::uint32_t>(padded_width);
        return origin;
    }

    const glyph_cache_entry*
    glyph_cache::insert(std::uint32_t key, std::uint32_t width, std::uint32_t height, const std::uint8_t* pixels)
    {
        if (const glyph_cache_entry* existing = find(key))
        {
            return existing;
        }

        glyph_cache_entry entry{};
        if (width == 0 || height == 0 || pixels == nullptr)
        {
            return &m_entries.emplace(key, entry).first->second;
        }

        // The first page with room, else a new one while any are left.
        std::optional<std::pair<std::uint32_t, std::uint32_t>> origin;
        std::size_t page_index = 0;
        for (; page_index < m_pages.size() && !origin; ++page_index)
        {
            origin = place(m_pages[page_index], width, height);
        }
        if (origin)
        {
            --page_index;
        }
        else
        {
            if (m_pages.size() >= m_max_pages)
            {
                return nullptr;
            }
            page fresh{};
            fresh.next_shelf_y = m_padding;
            origin = place(fresh, width, height);
            if (!origin)
            {
                // Larger than an empty page: no page will ever hold it.
                return nullptr;
            }
            fresh.pixels.assign(static_cast<std::size_t>(m_page_extent) * m_page_extent, 0);
            // A new page is uploaded whole.
            fresh.dirty =
                glyph_cache_region{static_cast<std::uint32_t>(m_pages.size()), 0, 0, m_page_extent, m_page_extent};
            m_pages.push_back(std::move(fresh));
            page_index = m_pages.size() - 1;
        }

        page& target = m_pages[page_index];
        const auto [x, y] = *origin;
        for (std::uint32_t row = 0; row < height; ++row)
        {
            std::memcpy(target.pixels.data() + static_cast<std::size_t>(y + row) * m_page_extent + x,
                        pixels + static_cast<std::size_t>(row) * width,
                        width);
        }

        if (target.dirty)
        {
            glyph_cache_region& dirty = *target.dirty;
            const std::uint32_t right = std::max(dirty.x + dirty.width, x + width);
            const std::uint32_t bottom = std::max(dirty.y + dirty.height, y + height);
            dirty.x = std::min(dirty.x, x);
            dirty.y = std::min(dirty.y, y);
            dirty.width = right - dirty.x;
            dirty.height = bottom - dirty.y;
        }
        else
        {
            target.dirty = glyph_cache_region{static_cast<std::uint32_t>(page_index), x, y, width, height};
        }

        const float texel = 1.0f / static_cast<float>(m_page_extent);
        entry.page = static_cast<std::uint32_t>(page_index);
        entry.x = x;
        entry.y = y;
        entry.width = width;
        entry.height = height;
        entry.uv_min = core::math::vec2{static_cast<float>(x) * texel, static_cast<float>(y) * texel};
        entry.uv_max = core::math::vec2{static_cast<float>(x + width) * texel, static_cast<float>(y + height) * texel};
        return &m_entries.emplace(key, entry).first->second;
    }

    const std::vector<std::uint8_t>& glyph_cache::page_pixels(std::size_t page) const
    {
        if (page >= m_pages.size())
        {
            throw std::out_of_range{"glyph_cache::page_pixels: no such page"};
        }
        return m_pages[page].pixels;
    }

    std::vector<glyph_cache_region> glyph_cache::take_dirty()
    {
        std::vector<glyph_cache_region> regions;
        for (page& each : m_pages)
        {
            if (each.dirty)
            {
                regions.push_back(*each.dirty);
                each.dirty.reset();
            }
        }
        return regions;
    }
} // namespace assets
