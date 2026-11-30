// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <assets/glyph_cache.hpp>
#include <assets/sdf_font.hpp>
#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A width x height bitmap whose every texel is @p value.
    std::vector<std::uint8_t> bitmap(std::uint32_t width, std::uint32_t height, std::uint8_t value)
    {
        return std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height, value);
    }

    // Whether two entries' texel rects, grown by @p padding on their right
    // and bottom, overlap on the same page.
    bool overlap(const assets::glyph_cache_entry& a, const assets::glyph_cache_entry& b, std::uint32_t padding)
    {
        return a.page == b.page && a.x < b.x + b.width + padding && b.x < a.x + a.width + padding &&
               a.y < b.y + b.height + padding && b.y < a.y + a.height + padding;
    }
} // namespace

TEST_CASE("glyph cache: a glyph is packed once and found again by its key")
{
    assets::glyph_cache cache{64, 2, 1};
    CHECK(cache.find(U'A') == nullptr);
    CHECK(cache.page_count() == 0);

    const std::vector<std::uint8_t> pixels = bitmap(10, 12, 200);
    const assets::glyph_cache_entry* entry = cache.insert(U'A', 10, 12, pixels.data());
    REQUIRE(entry != nullptr);
    CHECK(cache.page_count() == 1);
    CHECK(cache.find(U'A') == entry);
    CHECK(entry->width == 10);
    CHECK(entry->height == 12);
    // Kept a padding texel off the page's edges.
    CHECK(entry->x == 1);
    CHECK(entry->y == 1);

    // Asking again returns the same entry and packs nothing new.
    const std::vector<std::uint8_t> other = bitmap(30, 30, 7);
    CHECK(cache.insert(U'A', 30, 30, other.data()) == entry);
    CHECK(cache.size() == 1);
}

TEST_CASE("glyph cache: a glyph's texels land at its rect and its uvs address them")
{
    assets::glyph_cache cache{32, 1, 1};
    std::vector<std::uint8_t> pixels(4 * 3);
    for (std::size_t i = 0; i < pixels.size(); ++i)
    {
        pixels[i] = static_cast<std::uint8_t>(i + 1);
    }
    const assets::glyph_cache_entry* entry = cache.insert(U'x', 4, 3, pixels.data());
    REQUIRE(entry != nullptr);

    const std::vector<std::uint8_t>& page = cache.page_pixels(0);
    REQUIRE(page.size() == 32u * 32u);
    for (std::uint32_t row = 0; row < 3; ++row)
    {
        for (std::uint32_t column = 0; column < 4; ++column)
        {
            CHECK(page[(entry->y + row) * 32u + entry->x + column] == pixels[row * 4u + column]);
        }
    }
    // The padding around it stays empty.
    CHECK(page[(entry->y - 1) * 32u + entry->x] == 0);
    CHECK(page[entry->y * 32u + entry->x + 4] == 0);

    CHECK(entry->uv_min == core::math::vec2{1.0f / 32.0f, 1.0f / 32.0f});
    CHECK(entry->uv_max == core::math::vec2{5.0f / 32.0f, 4.0f / 32.0f});
}

TEST_CASE("glyph cache: packed glyphs never overlap, padding included")
{
    assets::glyph_cache cache{128, 4, 2};
    std::vector<const assets::glyph_cache_entry*> entries;
    for (char32_t key = 0; key < 60; ++key)
    {
        // A mix of heights so several shelves open.
        const std::uint32_t width = 5 + key % 11;
        const std::uint32_t height = 6 + (key * 7) % 13;
        const std::vector<std::uint8_t> pixels = bitmap(width, height, 1);
        const assets::glyph_cache_entry* entry = cache.insert(key, width, height, pixels.data());
        REQUIRE(entry != nullptr);
        CHECK(entry->x >= 2);
        CHECK(entry->y >= 2);
        CHECK(entry->x + entry->width + 2 <= 128);
        CHECK(entry->y + entry->height + 2 <= 128);
        entries.push_back(entry);
    }
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        for (std::size_t j = i + 1; j < entries.size(); ++j)
        {
            CHECK_FALSE(overlap(*entries[i], *entries[j], 2));
        }
    }
}

TEST_CASE("glyph cache: a full page opens the next one, up to the page limit")
{
    // A 16 x 16 page holds one 10 x 10 glyph with its padding.
    assets::glyph_cache cache{16, 2, 1};
    const std::vector<std::uint8_t> pixels = bitmap(10, 10, 9);

    const assets::glyph_cache_entry* first = cache.insert(U'a', 10, 10, pixels.data());
    REQUIRE(first != nullptr);
    CHECK(first->page == 0);

    const assets::glyph_cache_entry* second = cache.insert(U'b', 10, 10, pixels.data());
    REQUIRE(second != nullptr);
    CHECK(second->page == 1);
    CHECK(cache.page_count() == 2);

    // Both pages are full and no third is allowed.
    CHECK(cache.insert(U'c', 10, 10, pixels.data()) == nullptr);
    CHECK(cache.find(U'c') == nullptr);
    CHECK(cache.page_count() == 2);

    // The earlier entries are untouched.
    CHECK(cache.find(U'a') == first);
    CHECK(first->page == 0);
}

TEST_CASE("glyph cache: a glyph larger than a page is refused")
{
    assets::glyph_cache cache{16, 4, 1};
    const std::vector<std::uint8_t> pixels = bitmap(20, 4, 1);
    CHECK(cache.insert(U'W', 20, 4, pixels.data()) == nullptr);
    CHECK(cache.page_count() == 0);
}

TEST_CASE("glyph cache: a blank glyph is cached without texels")
{
    assets::glyph_cache cache{16, 1, 1};
    const assets::glyph_cache_entry* space = cache.insert(U' ', 0, 0, nullptr);
    REQUIRE(space != nullptr);
    CHECK(space->width == 0);
    CHECK(space->height == 0);
    CHECK(cache.page_count() == 0);
    CHECK(cache.take_dirty().empty());
}

TEST_CASE("glyph cache: the dirty record covers what was packed since it was last taken")
{
    assets::glyph_cache cache{64, 2, 1};
    const std::vector<std::uint8_t> pixels = bitmap(8, 8, 3);

    // A new page is reported whole.
    cache.insert(U'1', 8, 8, pixels.data());
    std::vector<assets::glyph_cache_region> dirty = cache.take_dirty();
    REQUIRE(dirty.size() == 1);
    CHECK(dirty[0].page == 0);
    CHECK(dirty[0].x == 0);
    CHECK(dirty[0].y == 0);
    CHECK(dirty[0].width == 64);
    CHECK(dirty[0].height == 64);
    CHECK(cache.take_dirty().empty());

    // Two more glyphs: one rect bounding both.
    const assets::glyph_cache_entry* second = cache.insert(U'2', 8, 8, pixels.data());
    const assets::glyph_cache_entry* third = cache.insert(U'3', 8, 8, pixels.data());
    REQUIRE(second != nullptr);
    REQUIRE(third != nullptr);
    dirty = cache.take_dirty();
    REQUIRE(dirty.size() == 1);
    CHECK(dirty[0].page == 0);
    CHECK(dirty[0].x == second->x);
    CHECK(dirty[0].y == second->y);
    CHECK(dirty[0].x + dirty[0].width == third->x + third->width);
    CHECK(dirty[0].y + dirty[0].height == third->y + third->height);

    // A cached key packs nothing, so nothing is dirty.
    cache.insert(U'2', 8, 8, pixels.data());
    CHECK(cache.take_dirty().empty());
}

TEST_CASE("glyph cache: a page that does not exist is an error")
{
    const assets::glyph_cache cache{16, 1, 1};
    CHECK_THROWS_AS(static_cast<void>(cache.page_pixels(0)), std::out_of_range);
}

TEST_CASE("sdf font: a file that cannot be read is an error")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_THROWS_AS(assets::sdf_font{"/nonexistent/alpha_engine_no_such_font.ttf"}, std::runtime_error);
}
