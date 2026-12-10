// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <assets/sdf_font.hpp>
#include <assets/text_shaping.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/ui/text_edit.hpp>
#include <tests/support/test_support.hpp>

namespace ui = rendering_engine::ui;

namespace
{
    std::string font_path(const char* relative)
    {
        return core::os::path_to_utf8(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / relative);
    }

    // The engine's default font (ASCII only) and the fixtures' subset of Noto Sans Arabic.
    struct fonts
    {
        fonts()
        {
            const tests::scoped_log_level quiet{core::logging::verbosity::warn};
            latin = std::make_unique<assets::sdf_font>(font_path("engine_content/fonts/DejaVuSans-ascii.ttf"));
            arabic = std::make_unique<assets::sdf_font>(font_path("tests/fixtures/fonts/NotoSansArabic-subset.ttf"));
        }

        assets::shaped_line shape(const std::u32string& text) const
        {
            const std::array<const assets::sdf_font*, 2> chain{latin.get(), arabic.get()};
            const assets::shaped_text shaped = assets::shape_text(ui::encode_utf8(text), chain);
            return shaped.lines.empty() ? assets::shaped_line{} : shaped.lines.front();
        }

        std::unique_ptr<assets::sdf_font> latin;
        std::unique_ptr<assets::sdf_font> arabic;
    };

    // A line whose glyph at each of @p clusters advances one unit, left to right.
    assets::shaped_line line_of(const std::vector<std::uint32_t>& clusters)
    {
        assets::shaped_line line;
        float pen = 0.0f;
        for (const std::uint32_t cluster : clusters)
        {
            assets::shaped_glyph glyph;
            glyph.glyph = 1;
            glyph.cluster = cluster;
            glyph.pen = pen;
            glyph.advance = 1.0f;
            line.glyphs.push_back(glyph);
            pen += 1.0f;
        }
        line.width = pen;
        return line;
    }
} // namespace

TEST_CASE("ui text edit: UTF-8 is encoded back from codepoints")
{
    CHECK(ui::encode_utf8(U"aéم日\U0001F600") == "a\xC3\xA9\xD9\x85\xE6\x97\xA5\xF0\x9F\x98\x80");
    CHECK(ui::encode_utf8(U"").empty());
}

TEST_CASE("ui text edit: typing inserts at the caret, in place of the selection, without control characters")
{
    ui::text_edit edit;
    edit.assign("held");
    CHECK(edit.caret == 4);
    CHECK(edit.insert("!"));
    CHECK(edit.utf8() == "held!");
    edit.move_to_end(false, false);
    CHECK(edit.insert("a\nb\tc"));
    CHECK(edit.utf8() == "abcheld!");
    CHECK(edit.caret == 3);

    // Shift+End selects to the end; typing replaces it.
    edit.move_to_end(true, true);
    CHECK(edit.selected() == "held!");
    CHECK(edit.insert("\xC3\xA9"));
    CHECK(edit.utf8() == "abc\xC3\xA9");
    CHECK(edit.caret == 4);
    CHECK_FALSE(edit.has_selection());
    CHECK_FALSE(edit.insert(""));
}

TEST_CASE("ui text edit: the length limit cuts what is typed and assigned")
{
    ui::text_edit edit;
    edit.max_length = 5;
    edit.assign("abcdefgh");
    CHECK(edit.utf8() == "abcde");
    CHECK_FALSE(edit.insert("x"));
    // Replacing a selection makes room for as much as it held.
    edit.move(-1, true);
    edit.move(-1, true);
    CHECK(edit.insert("xyz"));
    CHECK(edit.utf8() == "abcxy");
    CHECK(edit.text.size() == 5);
}

TEST_CASE("ui text edit: Backspace and Delete take the selection or a character, the caret moving between them")
{
    ui::text_edit edit;
    edit.assign("hello");
    CHECK(edit.erase_back());
    CHECK(edit.utf8() == "hell");
    edit.move(-1, false);
    edit.move(-1, false);
    CHECK(edit.caret == 2);
    CHECK(edit.erase_forward());
    CHECK(edit.utf8() == "hel");
    edit.move_to_end(false, false);
    CHECK_FALSE(edit.erase_back());
    edit.move_to_end(true, false);
    CHECK_FALSE(edit.erase_forward());

    // A move without Shift drops the selection at its side.
    edit.select_all();
    edit.move(-1, false);
    CHECK(edit.caret == 0);
    CHECK_FALSE(edit.has_selection());
    edit.select_all();
    edit.move(1, false);
    CHECK(edit.caret == 3);

    edit.select_all();
    CHECK(edit.erase_forward());
    CHECK(edit.utf8().empty());
}

TEST_CASE("ui text edit: undo takes back a run of typing as one step, and redo puts it back")
{
    ui::text_edit edit;
    edit.assign("");
    for (const char* letter : {"a", "b", "c"})
    {
        edit.insert(letter);
    }
    edit.move(-1, false);
    edit.insert("X");
    CHECK(edit.utf8() == "abXc");
    edit.erase_back();
    CHECK(edit.utf8() == "abc");

    CHECK(edit.undo());
    CHECK(edit.utf8() == "abXc");
    CHECK(edit.caret == 3);
    CHECK(edit.undo());
    CHECK(edit.utf8() == "abc");
    // The three letters typed in a row go together.
    CHECK(edit.undo());
    CHECK(edit.utf8().empty());
    CHECK_FALSE(edit.undo());

    CHECK(edit.redo());
    CHECK(edit.utf8() == "abc");
    CHECK(edit.redo());
    CHECK(edit.utf8() == "abXc");
    // A new edit drops what could be redone.
    edit.insert("!");
    CHECK_FALSE(edit.redo());

    // Assigning starts a new history.
    edit.assign("fresh");
    CHECK_FALSE(edit.undo());
}

TEST_CASE("ui text edit: a cut gives the selection and deletes it; a password shows a star per character")
{
    ui::text_edit edit;
    edit.assign("secret word");
    edit.move_to_end(false, false);
    for (int step = 0; step < 6; ++step)
    {
        edit.move(1, true);
    }
    CHECK(edit.cut() == "secret");
    CHECK(edit.utf8() == " word");
    CHECK(edit.cut().empty());

    edit.password = true;
    edit.assign("p\xC3\xA4ss");
    CHECK(edit.display() == U"****");
}

TEST_CASE("ui text edit: an input method's composition shows at the caret without changing the text")
{
    ui::text_edit edit;
    edit.assign("ab");
    edit.move(-1, false);
    edit.set_composition("\xE3\x81\x8B\xE3\x81\xAA", 1);
    CHECK(edit.utf8() == "ab");
    CHECK(edit.display() == U"aかなb");
    CHECK(edit.display_caret() == 2);
    // Committed, it is typed as any text, and the composition ends.
    edit.set_composition("", 0);
    edit.insert("\xE4\xBB\xAE");
    CHECK(edit.display() == U"a仮b");
    CHECK(edit.display_caret() == 2);
}

TEST_CASE("ui text edit: the caret steps and deletes whole clusters")
{
    // Four codepoints drawn as three clusters: the first two (a base and its mark) are one.
    const assets::shaped_line line = line_of({0, 2, 3});
    CHECK(ui::cluster_boundaries(line, 4) == std::vector<std::size_t>{0, 2, 3, 4});

    ui::text_edit edit;
    edit.assign("e\xCC\x81xy");
    REQUIRE(edit.text.size() == 4);
    edit.set_boundaries(ui::cluster_boundaries(line, 4));
    edit.move_to_end(false, false);
    edit.move(1, false);
    CHECK(edit.caret == 2);
    edit.move(-1, false);
    CHECK(edit.caret == 0);
    edit.move(1, false);
    CHECK(edit.erase_back());
    CHECK(edit.utf8() == "xy");
    CHECK(edit.caret == 0);

    // A cluster's caret is at its start, its leading edge.
    CHECK(ui::caret_offset(line, U"éxy", 1) == doctest::Approx(0.0f));
    CHECK(ui::caret_offset(line, U"éxy", 2) == doctest::Approx(1.0f));
    CHECK(ui::caret_offset(line, U"éxy", 4) == doctest::Approx(3.0f));
    CHECK(ui::caret_index_at(line, U"éxy", 0.4f) == 0);
    CHECK(ui::caret_index_at(line, U"éxy", 0.6f) == 2);
    CHECK(ui::caret_index_at(line, U"éxy", 10.0f) == 4);
}

TEST_CASE("ui text edit: in left-to-right text the caret walks right along the line")
{
    const fonts loaded;
    const std::u32string text = U"Hello";
    const assets::shaped_line line = loaded.shape(text);
    REQUIRE(line.glyphs.size() == 5);
    CHECK(ui::caret_offset(line, text, 0) == doctest::Approx(0.0f));
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        CHECK(ui::caret_offset(line, text, index + 1) > ui::caret_offset(line, text, index));
        CHECK(ui::caret_offset(line, text, index) == doctest::Approx(line.glyphs[index].pen));
    }
    CHECK(ui::caret_offset(line, text, text.size()) == doctest::Approx(line.width));
    // A point is given the boundary nearest it.
    const float between = 0.5f * (ui::caret_offset(line, text, 2) + ui::caret_offset(line, text, 3));
    CHECK(ui::caret_index_at(line, text, between - 0.01f) == 2);
    CHECK(ui::caret_index_at(line, text, between + 0.01f) == 3);
    CHECK(ui::caret_index_at(line, text, -1.0f) == 0);
}

TEST_CASE("ui text edit: in Arabic after Latin text the caret stands at each letter's right edge, walking left")
{
    const fonts loaded;
    // "ab " then an Arabic word, drawn last letter first at the right of the line.
    const std::u32string text = U"ab مرحبا";
    const assets::shaped_line line = loaded.shape(text);
    REQUIRE_FALSE(line.glyphs.empty());

    // Before the first Arabic letter: the right end of the line, where its first letter is drawn.
    CHECK(ui::caret_offset(line, text, 3) == doctest::Approx(line.width).epsilon(0.001));
    // Each letter on is further left.
    for (std::size_t index = 3; index < text.size(); ++index)
    {
        CHECK(ui::caret_offset(line, text, index + 1) < ui::caret_offset(line, text, index));
    }
    // At the end: the left edge of its last letter, right of the Latin text and its space.
    CHECK(ui::caret_offset(line, text, text.size()) > ui::caret_offset(line, text, 2));
    CHECK(ui::caret_offset(line, text, text.size()) < ui::caret_offset(line, text, text.size() - 1));
    // The Latin text keeps its carets left to right.
    CHECK(ui::caret_offset(line, text, 0) == doctest::Approx(0.0f));
    CHECK(ui::caret_offset(line, text, 1) < ui::caret_offset(line, text, 2));

    // A point at a caret's place is given that caret.
    for (std::size_t index = 0; index <= text.size(); ++index)
    {
        if (index == 3)
        {
            // The caret before the word and the one after the line's last drawn letter share the right end;
            // either answers it.
            continue;
        }
        CHECK(ui::caret_index_at(line, text, ui::caret_offset(line, text, index)) == index);
    }
}
