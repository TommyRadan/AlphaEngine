// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/rich_text.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace ui = rendering_engine::ui;

namespace
{
    ui::rich_run text(const char* value)
    {
        ui::rich_run run;
        run.text = value;
        return run;
    }
} // namespace

TEST_CASE("ui rich text: plain text is one run, brackets that are no tag included")
{
    CHECK(ui::parse_markup("Hello [world] [b").size() == 1);
    CHECK(ui::parse_markup("Hello [world] [b").front() == text("Hello [world] [b"));
    CHECK(ui::parse_markup("").empty());
    CHECK(ui::strip_markup("a [[literal] bracket") == "a [literal] bracket");
    // A tag with a bad argument is text too.
    CHECK(ui::strip_markup("[color=nope]x[/color] [size=-3]y") == "[color=nope]x [size=-3]y");
}

TEST_CASE("ui rich text: tags set bold, italic, colour and size, and nest")
{
    const std::vector<ui::rich_run> runs =
        ui::parse_markup("Plain [b]bold [i]both[/i][/b] [color=#ff0000]red [size=24]big[/size][/color]");
    REQUIRE(runs.size() == 6);
    CHECK(runs[0] == text("Plain "));
    CHECK(runs[1].text == "bold ");
    CHECK(runs[1].bold);
    CHECK_FALSE(runs[1].italic);
    CHECK(runs[2].text == "both");
    CHECK(runs[2].bold);
    CHECK(runs[2].italic);
    CHECK(runs[3] == text(" "));
    CHECK(runs[4].text == "red ");
    REQUIRE(runs[4].color.has_value());
    CHECK(runs[4].color->r == 255);
    CHECK(runs[4].color->g == 0);
    CHECK_FALSE(runs[4].size.has_value());
    CHECK(runs[5].text == "big");
    CHECK(runs[5].size == 24.0f);
    CHECK(runs[5].color.has_value());
    // Nothing follows the last tag, so no empty run is left at the end.
    CHECK(ui::parse_markup("[size=12.5px]x").front().size == doctest::Approx(12.5f));
    CHECK(ui::parse_markup("[size=1.2.3]x").front().text == "[size=1.2.3]x");
}

TEST_CASE("ui rich text: a closing tag ends the innermost of its name and those inside it")
{
    const std::vector<ui::rich_run> runs = ui::parse_markup("[b]a[i]b[/b]c[/i]d");
    REQUIRE(runs.size() == 3);
    CHECK(runs[0].text == "a");
    CHECK(runs[0].bold);
    CHECK(runs[1].text == "b");
    CHECK(runs[1].italic);
    // [/b] closed the [i] opened inside it; the stray [/i] is dropped.
    CHECK(runs[2] == text("cd"));
}

TEST_CASE("ui rich text: an icon is a run of its own in the style around it")
{
    const std::vector<ui::rich_run> runs =
        ui::parse_markup("[color=yellow]x[/color] 3 [icon= coin ][b][icon=heart][/b]");
    REQUIRE(runs.size() == 4);
    CHECK(runs[1] == text(" 3 "));
    CHECK(runs[2].icon == "coin");
    CHECK(runs[2].text.empty());
    CHECK(runs[3].icon == "heart");
    CHECK(runs[3].bold);
    CHECK(ui::strip_markup("3 [icon=coin] coins") == "3  coins");
}

TEST_CASE("ui rich text: a line that does not fit keeps what ends before the ellipsis's room")
{
    const std::array<float, 5> ends{10.0f, 20.0f, 30.0f, 40.0f, 50.0f};
    // It fits: everything is kept, no ellipsis.
    CHECK(ui::ellipsis_keep(ends, 50.0f, 12.0f) == 5);
    CHECK(ui::ellipsis_keep(ends, 60.0f, 12.0f) == 5);
    // 45 wide with a 12 wide ellipsis: the pieces ending by 33.
    CHECK(ui::ellipsis_keep(ends, 45.0f, 12.0f) == 3);
    CHECK(ui::ellipsis_keep(ends, 32.0f, 12.0f) == 2);
    // No room even for the first piece and the ellipsis.
    CHECK(ui::ellipsis_keep(ends, 15.0f, 12.0f) == 0);
    CHECK(ui::ellipsis_keep({}, 10.0f, 12.0f) == 0);
}

TEST_CASE("ui rich text: the style properties of rich text and ellipses cascade")
{
    std::string error;
    const std::optional<ui::stylesheet> sheet = ui::parse_stylesheet(R"(
        panel { font-bold: "fonts/Sans-Bold.ttf"; font-italic: "fonts/Sans-Italic.ttf";
                icon-atlas: "ui/icons.icons.json"; text-overflow: ellipsis; }
        label { white-space: nowrap; }
    )",
                                                                     error);
    REQUIRE(sheet.has_value());
    std::vector<ui::style_node> nodes(2);
    nodes[0].type = "panel";
    nodes[1].type = "label";
    nodes[1].parent = 0;
    const std::array<const ui::stylesheet*, 1> sheets{&*sheet};
    const std::vector<ui::computed_style> styles = ui::compute_styles(nodes, sheets);
    REQUIRE(styles.size() == 2);
    CHECK(styles[0].text_ellipsis);
    // The faces and the atlas are inherited; the overflow is not.
    CHECK(styles[1].font_bold == "fonts/Sans-Bold.ttf");
    CHECK(styles[1].font_italic == "fonts/Sans-Italic.ttf");
    CHECK(styles[1].font_bold_italic.empty());
    CHECK(styles[1].icon_atlas == "ui/icons.icons.json");
    CHECK_FALSE(styles[1].text_ellipsis);
    CHECK_FALSE(styles[1].text_wrap);
    CHECK(ui::parse_style_color("#ff8000")->g == 128);
}

TEST_CASE("ui rich text: a document's label keeps its rich flag through a save")
{
    std::string error;
    const std::optional<ui::document> doc = ui::parse_document(R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "gold", "type": "label", "text": "[icon=coin] 12", "rich": true },
                     { "name": "plain", "type": "label", "text": "[b]as it is" } ] })",
                                                               error);
    REQUIRE(doc.has_value());
    CHECK(doc->widgets[0].rich);
    CHECK_FALSE(doc->widgets[1].rich);
    const std::optional<ui::document> again = ui::parse_document(ui::serialize_document(*doc), error);
    REQUIRE(again.has_value());
    CHECK(again->widgets[0].rich);
    CHECK_FALSE(again->widgets[1].rich);
    CHECK_FALSE(ui::parse_document(R"({ "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "x", "type": "label", "rich": "yes" } ] })",
                                   error)
                    .has_value());
}

TEST_CASE("ui rich text: a prompt is the icon its resolver names for the action")
{
    const ui::prompt_resolver prompts = [](std::string_view action)
    { return action == "jump" ? std::string{"key_space"} : std::string{}; };
    const std::vector<ui::rich_run> runs = ui::parse_markup("Press [action=jump] to jump[action=fly]", prompts);
    REQUIRE(runs.size() == 3);
    CHECK(runs[1].icon == "key_space");
    // An action with no prompt, or no resolver, shows nothing.
    CHECK(runs[2] == text(" to jump"));
    CHECK(ui::parse_markup("[action=jump]").empty());
}
