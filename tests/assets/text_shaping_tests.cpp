// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <assets/sdf_font.hpp>
#include <assets/text_shaping.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::string font_path(const char* relative)
    {
        return core::os::path_to_utf8(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / relative);
    }

    // The engine's default font (ASCII only) and the fixtures' subsets of Noto Sans Arabic and Noto Sans JP.
    struct fonts
    {
        fonts()
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::warn};
            latin = std::make_unique<assets::sdf_font>(font_path("engine_content/fonts/DejaVuSans-ascii.ttf"));
            arabic = std::make_unique<assets::sdf_font>(font_path("tests/fixtures/fonts/NotoSansArabic-subset.ttf"));
            japanese = std::make_unique<assets::sdf_font>(font_path("tests/fixtures/fonts/NotoSansJP-subset.ttf"));
        }

        std::unique_ptr<assets::sdf_font> latin;
        std::unique_ptr<assets::sdf_font> arabic;
        std::unique_ptr<assets::sdf_font> japanese;
    };

    std::vector<std::uint32_t> clusters(const assets::shaped_line& line)
    {
        std::vector<std::uint32_t> out;
        for (const assets::shaped_glyph& glyph : line.glyphs)
        {
            out.push_back(glyph.cluster);
        }
        return out;
    }

    std::vector<std::uint32_t> faces(const assets::shaped_line& line)
    {
        std::vector<std::uint32_t> out;
        for (const assets::shaped_glyph& glyph : line.glyphs)
        {
            out.push_back(glyph.face);
        }
        return out;
    }

    // Every glyph's pen follows the one before it by that glyph's advance.
    void check_pens(const assets::shaped_line& line)
    {
        float pen = 0.0f;
        for (const assets::shaped_glyph& glyph : line.glyphs)
        {
            CHECK(glyph.pen == doctest::Approx(pen));
            CHECK(glyph.advance >= 0.0f);
            pen += glyph.advance;
        }
        CHECK(line.width == doctest::Approx(pen));
        CHECK(line.width > 0.0f);
    }
} // namespace

TEST_CASE("text shaping: UTF-8 decodes, and a malformed sequence is the replacement character")
{
    CHECK(assets::decode_utf8("abc") == U"abc");
    CHECK(assets::decode_utf8("Gr\xC3\xBC\xC3\x9F \xE6\x97\xA5\xE6\x9C\xAC \xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7") ==
          U"Gr\u00FC\u00DF \u65E5\u672C \u0645\u0631\u062D\u0628\u0627");
    CHECK(assets::decode_utf8("\xF0\x9F\x98\x80") == U"\U0001F600");
    // A lone continuation byte, a truncated sequence, an overlong encoding and a surrogate.
    CHECK(assets::decode_utf8("a\x80z") == U"a\uFFFDz");
    CHECK(assets::decode_utf8("a\xE6\x97") == U"a\uFFFD\uFFFD");
    CHECK(assets::decode_utf8("\xC0\xAF") == U"\uFFFD\uFFFD");
    CHECK(assets::decode_utf8("\xED\xA0\x80") == U"\uFFFD\uFFFD\uFFFD");
}

TEST_CASE("text shaping: a left-to-right paragraph draws an Arabic word right to left, a number in it left to right")
{
    // "abc ", an Arabic word and a space, then "123": the number after Arabic letters belongs with them.
    const std::u32string text = U"abc \u0645\u0631\u062D\u0628\u0627 123";
    assets::text_direction direction{};
    const std::vector<std::uint8_t> levels =
        assets::bidi_levels(text, assets::paragraph_direction::automatic, &direction);
    CHECK(direction == assets::text_direction::left_to_right);
    CHECK(levels == std::vector<std::uint8_t>{0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2});

    const std::vector<assets::bidi_run> runs = assets::visual_runs(text);
    REQUIRE(runs.size() == 3);
    CHECK(runs[0].begin == 0);
    CHECK(runs[0].direction() == assets::text_direction::left_to_right);
    // The number reads to the left of the Arabic word it follows.
    CHECK(runs[1].begin == 10);
    CHECK(runs[1].end == 13);
    CHECK(runs[2].begin == 4);
    CHECK(runs[2].end == 10);
    CHECK(runs[2].direction() == assets::text_direction::right_to_left);
}

TEST_CASE(
    "text shaping: a paragraph whose first letter is Arabic reads right to left, a Latin word in it left to right")
{
    const std::u32string text = U"\u0645\u0631\u062D\u0628\u0627 abc.";
    assets::text_direction direction{};
    const std::vector<assets::bidi_run> runs =
        assets::visual_runs(text, assets::paragraph_direction::automatic, &direction);
    CHECK(direction == assets::text_direction::right_to_left);
    // Drawn left to right: the full stop (which ends the right-to-left paragraph), "abc", then the Arabic word.
    REQUIRE(runs.size() == 3);
    CHECK(runs[0].begin == 9);
    CHECK(runs[1].begin == 6);
    CHECK(runs[1].direction() == assets::text_direction::left_to_right);
    CHECK(runs[2].begin == 0);
    CHECK(runs[2].end == 6);

    // A forced direction wins over the first letter.
    assets::visual_runs(text, assets::paragraph_direction::left_to_right, &direction);
    CHECK(direction == assets::text_direction::left_to_right);
}

TEST_CASE("text shaping: a number's separators and terminators stay with it inside right-to-left text")
{
    // "version 2.0 of": the full stop between the digits keeps "2.0" one left-to-right run.
    const std::u32string version = U"\u0627\u0644\u0625\u0635\u062F\u0627\u0631 2.0 \u0645\u0646";
    const std::vector<std::uint8_t> levels = assets::bidi_levels(version);
    CHECK(levels[8] == 2);
    CHECK(levels[9] == 2);
    CHECK(levels[10] == 2);
    const std::vector<assets::bidi_run> runs = assets::visual_runs(version);
    REQUIRE(runs.size() == 3);
    CHECK(runs[1].begin == 8);
    CHECK(runs[1].end == 11);

    // In Hebrew, whose numbers stay European, a currency sign beside a number and a hyphen between two go with
    // it; a full stop after one does not.
    CHECK(assets::bidi_levels(U"\u05E9\u05DC\u05D5\u05DD $5-6.") ==
          std::vector<std::uint8_t>{1, 1, 1, 1, 1, 2, 2, 2, 2, 1});
}

TEST_CASE("text shaping: the edge cases of the levels hold")
{
    // A currency sign before a number at the start of a forced right-to-left line goes with the number.
    CHECK(assets::bidi_levels(U"$5", assets::paragraph_direction::right_to_left) == std::vector<std::uint8_t>{2, 2});

    // An Arabic number in a left-to-right line with no right-to-left letter: even levels alone, and the runs keep
    // their logical order.
    const std::u32string arabic_digits = U"x \u0661\u0662";
    CHECK(assets::bidi_levels(arabic_digits) == std::vector<std::uint8_t>{0, 0, 2, 2});
    const std::vector<assets::bidi_run> even = assets::visual_runs(arabic_digits);
    REQUIRE(even.size() == 2);
    CHECK(even[0].begin == 0);
    CHECK(even[1].begin == 2);

    // Whitespace at the end of a forced right-to-left line takes the paragraph's level.
    CHECK(assets::bidi_levels(U"abc  ", assets::paragraph_direction::right_to_left) ==
          std::vector<std::uint8_t>{2, 2, 2, 1, 1});

    // A combining mark at the start of a line takes the paragraph's direction.
    CHECK(assets::bidi_levels(U"\u064Eabc") == std::vector<std::uint8_t>{0, 0, 0, 0});
    CHECK(assets::bidi_levels(U"\u064E\u0645") == std::vector<std::uint8_t>{1, 1});

    // Arabic and Hebrew punctuation is strong right to left: the Arabic question mark ends the Arabic phrase in a
    // left-to-right line.
    const std::u32string question = U"Name: \u0645\u0627 \u0627\u0633\u0645\u0643\u061F";
    const std::vector<std::uint8_t> levels = assets::bidi_levels(question);
    CHECK(levels.back() == 1);
    const std::vector<assets::bidi_run> runs = assets::visual_runs(question);
    REQUIRE(runs.size() == 2);
    CHECK(runs[1].begin == 6);
    CHECK(runs[1].end == question.size());
    CHECK(assets::bidi_levels(U"\u05D0\u05BE\u05D1") == std::vector<std::uint8_t>{1, 1, 1});
}

TEST_CASE("text shaping: Arabic is shaped right to left, its letters joined")
{
    const fonts loaded;
    const std::array<const assets::sdf_font*, 1> chain{loaded.arabic.get()};
    const assets::shaped_text shaped = assets::shape_text("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7", chain);
    REQUIRE(shaped.lines.size() == 1);
    CHECK_FALSE(shaped.first_missing.has_value());
    const assets::shaped_line& line = shaped.lines[0];
    CHECK(line.direction == assets::text_direction::right_to_left);
    check_pens(line);
    // Drawn from the last letter to the first; a letter may be drawn as a base and its dots, which do not
    // advance.
    const std::vector<std::uint32_t> drawn = clusters(line);
    REQUIRE(drawn.size() >= 5);
    CHECK(drawn.front() == 4);
    CHECK(drawn.back() == 0);
    CHECK(std::is_sorted(drawn.rbegin(), drawn.rend()));

    // Joined letters take their contextual forms, not the isolated forms the character map gives: the first
    // letter its initial form, the last one its final form.
    const std::u32string letters = U"\u0645\u0631\u062D\u0628\u0627";
    CHECK(line.glyphs.back().glyph != loaded.arabic->glyph_index(letters[0]));
    CHECK(line.glyphs.front().glyph != loaded.arabic->glyph_index(letters[4]));
    // Every glyph rasterizes.
    for (const assets::shaped_glyph& glyph : line.glyphs)
    {
        CHECK(loaded.arabic->rasterize_glyph(glyph.glyph).has_value());
    }
}

TEST_CASE("text shaping: Japanese is shaped left to right from the fallback face, a glyph per character")
{
    const fonts loaded;
    const std::array<const assets::sdf_font*, 3> chain{loaded.latin.get(), loaded.arabic.get(), loaded.japanese.get()};
    const assets::shaped_text shaped =
        assets::shape_text("\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF", chain);
    REQUIRE(shaped.lines.size() == 1);
    CHECK_FALSE(shaped.first_missing.has_value());
    const assets::shaped_line& line = shaped.lines[0];
    CHECK(line.direction == assets::text_direction::left_to_right);
    CHECK(clusters(line) == std::vector<std::uint32_t>{0, 1, 2, 3, 4});
    CHECK(faces(line) == std::vector<std::uint32_t>(5, 2));
    check_pens(line);
    // Kana are full width, one em each: drawn from a fallback face at the primary face's em size, every one
    // advances one of the primary face's ems.
    const float primary_em = loaded.latin->em_size() / loaded.latin->base_size();
    for (const assets::shaped_glyph& glyph : line.glyphs)
    {
        CHECK(glyph.advance == doctest::Approx(primary_em).epsilon(0.01));
        CHECK(glyph.scale == doctest::Approx(primary_em / loaded.japanese->em_size()));
    }
}

TEST_CASE("text shaping: a line of several scripts takes each from the first face of the chain that has it")
{
    const fonts loaded;
    const std::array<const assets::sdf_font*, 3> chain{loaded.latin.get(), loaded.arabic.get(), loaded.japanese.get()};
    const assets::shaped_text shaped =
        assets::shape_text("Hi \xE6\x97\xA5\xE6\x9C\xAC\nabc \xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7", chain);
    REQUIRE(shaped.lines.size() == 2);

    const assets::shaped_line& first = shaped.lines[0];
    CHECK(first.direction == assets::text_direction::left_to_right);
    CHECK(clusters(first) == std::vector<std::uint32_t>{0, 1, 2, 3, 4});
    // The space stays with the Latin face before it.
    CHECK(faces(first) == std::vector<std::uint32_t>{0, 0, 0, 2, 2});
    check_pens(first);

    const assets::shaped_line& second = shaped.lines[1];
    CHECK(second.direction == assets::text_direction::left_to_right);
    // "abc " from the Latin face, then the Arabic word from its own, drawn last letter first.
    const std::vector<std::uint32_t> drawn = clusters(second);
    const std::vector<std::uint32_t> drawn_faces = faces(second);
    REQUIRE(drawn.size() >= 9);
    CHECK(std::vector<std::uint32_t>(drawn.begin(), drawn.begin() + 4) == std::vector<std::uint32_t>{0, 1, 2, 3});
    CHECK(std::vector<std::uint32_t>(drawn_faces.begin(), drawn_faces.begin() + 4) == std::vector<std::uint32_t>(4, 0));
    CHECK(drawn[4] == 8);
    CHECK(drawn.back() == 4);
    CHECK(std::is_sorted(drawn.rbegin(), drawn.rend() - 4));
    CHECK(std::all_of(drawn_faces.begin() + 4, drawn_faces.end(), [](std::uint32_t face) { return face == 1; }));
    check_pens(second);
}

TEST_CASE("text shaping: a codepoint no face has is left out and reported, and empty text has no line")
{
    const fonts loaded;
    const std::array<const assets::sdf_font*, 1> chain{loaded.latin.get()};
    const assets::shaped_text shaped = assets::shape_text("Hi \xCE\xA9x", chain);
    REQUIRE(shaped.lines.size() == 1);
    CHECK(shaped.first_missing == U'\u03A9');
    CHECK(clusters(shaped.lines[0]) == std::vector<std::uint32_t>{0, 1, 2, 4});

    CHECK(assets::shape_text("", chain).lines.empty());
    CHECK(assets::shape_text("a\n", chain).lines.size() == 2);
    CHECK(assets::shape_text("abc", std::span<const assets::sdf_font* const>{}).lines.empty());
}
