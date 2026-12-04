// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file glyph_cache.hpp
 * @brief Single-channel glyph bitmaps packed on demand into atlas pages.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>

namespace assets
{
    /** @brief Where a cached glyph's bitmap sits: its page and its texel rect there. */
    struct glyph_cache_entry
    {
        std::uint32_t page{0};
        std::uint32_t x{0};
        std::uint32_t y{0};
        std::uint32_t width{0};
        std::uint32_t height{0};
        // The texel rect in normalised page coordinates, (0, 0) at the
        // page's top-left texel; empty for a blank glyph.
        core::math::vec2 uv_min{0.0f, 0.0f};
        core::math::vec2 uv_max{0.0f, 0.0f};
    };

    /** @brief A rect of one page whose texels changed since they were last taken. */
    struct glyph_cache_region
    {
        std::uint32_t page{0};
        std::uint32_t x{0};
        std::uint32_t y{0};
        std::uint32_t width{0};
        std::uint32_t height{0};
    };

    /**
     * @brief A glyph cache: single-channel bitmaps (a signed distance field,
     *        a coverage mask) packed, the first time each is asked for, into
     *        square atlas pages, and found again by key.
     *
     * Each page is @ref page_extent texels square, one byte per texel, and
     * is packed in shelves: rows as tall as the first glyph that opened
     * them, filled left to right, a glyph going on the shortest shelf it
     * fits. When no shelf of any page has room a page is added, up to
     * @ref max_pages; nothing is ever evicted, so an entry, and the uv rect
     * a renderer built quads from, stays valid for the cache's lifetime.
     * Glyphs are kept @c padding texels apart (and from the page's edges),
     * zero texels a bilinear sample at a glyph's edge reads instead of its
     * neighbour.
     *
     * The cache holds only CPU data: whoever uploads the pages reads them
     * through @ref page_pixels and keeps them current with the regions
     * @ref take_dirty reports.
     */
    class ALPHA_API glyph_cache
    {
    public:
        static constexpr std::uint32_t default_page_extent = 1024;
        static constexpr std::uint32_t default_max_pages = 8;
        static constexpr std::uint32_t default_padding = 1;

        /**
         * @brief An empty cache; its first page is added with its first
         *        glyph. @p page_extent and @p max_pages are at least 1.
         */
        explicit glyph_cache(std::uint32_t page_extent = default_page_extent,
                             std::uint32_t max_pages = default_max_pages,
                             std::uint32_t padding = default_padding);

        /** @brief The entry cached under @p key, or @c nullptr. */
        const glyph_cache_entry* find(std::uint32_t key) const;

        /**
         * @brief Packs the @p width x @p height bitmap at @p pixels (rows of
         *        @p width bytes, top row first) under @p key and returns its
         *        entry; a key already cached returns its entry unchanged.
         *        A blank glyph (zero width or height) takes no texels.
         *        Returns @c nullptr, caching nothing, when the bitmap does
         *        not fit a page or every page allowed is full.
         */
        const glyph_cache_entry*
        insert(std::uint32_t key, std::uint32_t width, std::uint32_t height, const std::uint8_t* pixels);

        /** @brief Pages in use. */
        std::size_t page_count() const noexcept
        {
            return m_pages.size();
        }

        std::uint32_t page_extent() const noexcept
        {
            return m_page_extent;
        }

        std::uint32_t max_pages() const noexcept
        {
            return m_max_pages;
        }

        /** @brief Glyphs cached, blank ones included. */
        std::size_t size() const noexcept
        {
            return m_entries.size();
        }

        /** @brief Page @p page's texels, @ref page_extent squared, top row first. */
        const std::vector<std::uint8_t>& page_pixels(std::size_t page) const;

        /**
         * @brief The texels written since the last call, one bounding rect
         *        per page that changed, in page order; a page added since
         *        then reports all of it. Clears the record.
         */
        std::vector<glyph_cache_region> take_dirty();

    private:
        struct shelf
        {
            std::uint32_t y{0};
            std::uint32_t height{0};
            // The next free column.
            std::uint32_t x{0};
        };

        struct page
        {
            std::vector<std::uint8_t> pixels;
            std::vector<shelf> shelves;
            // The first row no shelf covers.
            std::uint32_t next_shelf_y{0};
            // The bounding rect of the texels written since take_dirty.
            std::optional<glyph_cache_region> dirty;
        };

        // Finds room for a padded @p width x @p height box on @p target and
        // returns its top-left texel, opening a shelf if needed.
        std::optional<std::pair<std::uint32_t, std::uint32_t>>
        place(page& target, std::uint32_t width, std::uint32_t height) const;

        std::uint32_t m_page_extent;
        std::uint32_t m_max_pages;
        std::uint32_t m_padding;
        std::vector<page> m_pages;
        std::unordered_map<std::uint32_t, glyph_cache_entry> m_entries;
    };
} // namespace assets
