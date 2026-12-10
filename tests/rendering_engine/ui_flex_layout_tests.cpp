// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/flex_layout.hpp>
#include <rendering_engine/ui/label.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    ui::document document(const std::string& rules, const std::string& widgets)
    {
        std::string error;
        const std::string text =
            R"({ "format": "alphaengine.ui", "version": 2, "rules": ")" + rules + R"(", "widgets": )" + widgets + " }";
        std::optional<ui::document> doc = ui::parse_document(text, error);
        INFO(error);
        REQUIRE(doc.has_value());
        return *doc;
    }

    // Text 10 points a character and 20 points a line, wrapped at spaces to the width it is given.
    math::vec2 measure_text(const std::string& text, std::optional<float> width)
    {
        const auto width_of = [](std::string_view line) { return 10.0f * static_cast<float>(line.size()); };
        const std::vector<std::string> lines = ui::wrap_lines(text, width.value_or(1e9f), width_of);
        float widest = 0.0f;
        for (const std::string& line : lines)
        {
            widest = std::max(widest, width_of(line));
        }
        return math::vec2{widest, 20.0f * static_cast<float>(lines.size())};
    }

    // Lays @p doc out on a 1280 x 720 drawable, labels measured as their text, and the rects resolved there by name.
    struct laid_out
    {
        std::map<std::string, ui::rect> rects;
        std::map<std::string, bool> in_flow;

        laid_out(const ui::document& doc, ui::layout_context context = {})
        {
            const std::vector<const ui::widget*> widgets = ui::document_widgets(doc);
            context.measure = [widgets](std::size_t index,
                                        std::optional<float> width,
                                        std::optional<float>) -> std::optional<math::vec2>
            {
                if (widgets[index]->kind != ui::widget_kind::label)
                {
                    return std::nullopt;
                }
                return measure_text(widgets[index]->text, width);
            };
            const math::vec2 drawable = context.drawable.x > 0.0f ? context.drawable : math::vec2{1280.0f, 720.0f};
            for (const ui::placed_widget& placed : ui::place_document(doc, ui::style_document(doc), context))
            {
                rects[placed.source->name] = placed.rect.resolve(ui::drawable_rect(drawable));
                in_flow[placed.source->name] = placed.in_flow;
            }
        }

        math::vec2 size(const std::string& name) const
        {
            return rects.at(name).size();
        }

        math::vec2 at(const std::string& name) const
        {
            return rects.at(name).min;
        }
    };

    bool near(const math::vec2& a, const math::vec2& b)
    {
        return std::abs(a.x - b.x) < 1e-3f && std::abs(a.y - b.y) < 1e-3f;
    }
} // namespace

TEST_CASE("ui flex layout: lines wrap at the last space within the width")
{
    const auto width_of = [](std::string_view line) { return 10.0f * static_cast<float>(line.size()); };
    CHECK(ui::wrap_lines("one two three", 80.0f, width_of) == std::vector<std::string>{"one two", "three"});
    CHECK(ui::wrap_lines("one two three", 1000.0f, width_of) == std::vector<std::string>{"one two three"});
    // A word wider than the line keeps a line of its own; a newline always breaks.
    CHECK(ui::wrap_lines("a enormousword b\nc", 50.0f, width_of) ==
          std::vector<std::string>{"a", "enormousword", "b", "c"});
    CHECK(ui::wrap_lines("", 50.0f, width_of) == std::vector<std::string>{""});
}

TEST_CASE("ui flex layout: a column stacks its children with gaps and padding, and a label wraps to its width")
{
    const ui::document doc =
        document(".list { display: flex; flex-direction: column; gap: 4px; padding: 10px; width: 200px; height: auto }",
                 R"([ { "name": "list", "type": "group", "classes": ["list"], "position": [100, 50],
               "children": [ { "name": "first", "type": "panel", "size": [50, 30] },
                             { "name": "note", "type": "label", "text": "a line of text that wraps" } ] } ])");
    const laid_out layout{doc};
    CHECK(layout.in_flow.at("first"));
    CHECK_FALSE(layout.in_flow.at("list"));
    // Stretched across the content box, 180 wide.
    CHECK(near(layout.at("first"), {110.0f, 60.0f}));
    CHECK(near(layout.size("first"), {180.0f, 30.0f}));
    // 18 characters to a 180-point line: "a line of text" / "that wraps".
    CHECK(near(layout.at("note"), {110.0f, 94.0f}));
    CHECK(near(layout.size("note"), {180.0f, 40.0f}));
    // The auto height wraps its content: padding, 30, the gap, 40, padding.
    CHECK(near(layout.size("list"), {200.0f, 94.0f}));
}

TEST_CASE("ui flex layout: children grow into the free space and shrink when there is too little")
{
    const ui::document grow =
        document(".row { display: flex; width: 300px; height: 40px } .one { flex-grow: 1 } .two { flex-grow: 2 }",
                 R"([ { "name": "row", "type": "group", "classes": ["row"],
               "children": [ { "name": "a", "type": "panel", "classes": ["one"], "size": [50, 40] },
                             { "name": "b", "type": "panel", "classes": ["two"], "size": [100, 40] } ] } ])");
    const laid_out grown{grow};
    // 150 points left over, split one to two.
    CHECK(grown.size("a").x == doctest::Approx(100.0f));
    CHECK(grown.size("b").x == doctest::Approx(200.0f));

    const ui::document shrink = document(".row { display: flex; width: 300px; height: 40px }",
                                         R"([ { "name": "row", "type": "group", "classes": ["row"],
                        "children": [ { "name": "a", "type": "panel", "size": [200, 40] },
                                      { "name": "b", "type": "panel", "size": [200, 40] } ] } ])");
    const laid_out shrunk{shrink};
    CHECK(shrunk.size("a").x == doctest::Approx(150.0f));
    CHECK(shrunk.size("b").x == doctest::Approx(150.0f));
    CHECK(shrunk.at("b").x == doctest::Approx(150.0f));
}

TEST_CASE("ui flex layout: minimum and maximum sizes hold a child that grows or shrinks")
{
    const ui::document doc = document(
        ".row { display: flex; width: 300px; height: 40px } .wide { flex-grow: 1; max-width: 80px } "
        ".rest { flex-grow: 1 } .firm { min-width: 120px } .narrow { display: flex; width: 200px; height: 40px }",
        R"([ { "name": "row", "type": "group", "classes": ["row"],
               "children": [ { "name": "capped", "type": "panel", "classes": ["wide"], "size": [10, 40] },
                             { "name": "rest", "type": "panel", "classes": ["rest"], "size": [10, 40] } ] },
             { "name": "tight", "type": "group", "classes": ["narrow"], "position": [0, 100],
               "children": [ { "name": "kept", "type": "panel", "classes": ["firm"], "size": [200, 40] },
                             { "name": "given", "type": "panel", "size": [200, 40] } ] } ])");
    const laid_out layout{doc};
    CHECK(layout.size("capped").x == doctest::Approx(80.0f));
    CHECK(layout.size("rest").x == doctest::Approx(220.0f));
    // Both shrink by the same share, but the first only down to its minimum.
    CHECK(layout.size("kept").x == doctest::Approx(120.0f));
    CHECK(layout.size("given").x == doctest::Approx(80.0f));
}

TEST_CASE("ui flex layout: a row sized to its content widens as its label's text grows")
{
    const std::string rules = ".row { display: flex; width: auto; height: auto; padding: 8px; column-gap: 6px; "
                              "align-items: center }";
    const auto row = [&rules](const std::string& text)
    {
        return document(
            rules,
            R"([ { "name": "row", "type": "panel", "classes": ["row"], "anchor": "center", "pivot": "center",
                               "children": [ { "name": "icon", "type": "panel", "size": [24, 24] },
                                             { "name": "caption", "type": "label", "text": ")" +
                text + R"(" } ] } ])");
    };
    const laid_out short_text{row("Play")};
    const laid_out long_text{row("Play the game")};
    CHECK(short_text.size("row").x == doctest::Approx(8.0f + 24.0f + 6.0f + 40.0f + 8.0f));
    CHECK(long_text.size("row").x == doctest::Approx(8.0f + 24.0f + 6.0f + 130.0f + 8.0f));
    // Still centred on its anchor, and the label beside the icon, centred across the row.
    CHECK((long_text.at("row").x + long_text.size("row").x * 0.5f) == doctest::Approx(640.0f));
    CHECK(long_text.at("caption").x == doctest::Approx(long_text.at("icon").x + 30.0f));
    CHECK(short_text.size("row").y == doctest::Approx(40.0f));
    CHECK(short_text.at("icon").y == doctest::Approx(short_text.at("row").y + 8.0f));
    CHECK(short_text.at("caption").y == doctest::Approx(short_text.at("row").y + 10.0f));
}

TEST_CASE("ui flex layout: a grid fits as many columns as its minimum cell width allows")
{
    const ui::document doc =
        document(".grid { display: grid; grid-min-column-width: 120px; gap: 10px; width: 500px; height: auto }",
                 R"([ { "name": "grid", "type": "group", "classes": ["grid"],
               "children": [ { "name": "c0", "type": "panel", "size": [10, 30] },
                             { "name": "c1", "type": "panel", "size": [10, 50] },
                             { "name": "c2", "type": "panel", "size": [10, 30] },
                             { "name": "c3", "type": "panel", "size": [10, 20] },
                             { "name": "c4", "type": "panel", "size": [10, 20] } ] } ])");
    const laid_out layout{doc};
    // Three columns fit: (500 + 10) / (120 + 10); each (500 - 20) / 3 wide.
    CHECK(near(layout.size("c0"), {160.0f, 50.0f}));
    CHECK(near(layout.at("c1"), {170.0f, 0.0f}));
    CHECK(near(layout.at("c2"), {340.0f, 0.0f}));
    // The second row starts under the tallest of the first, past the gap.
    CHECK(near(layout.at("c3"), {0.0f, 60.0f}));
    CHECK(near(layout.at("c4"), {170.0f, 60.0f}));
    CHECK(near(layout.size("grid"), {500.0f, 80.0f}));

    // Narrower, two columns fit.
    const ui::document narrow =
        document(".grid { display: grid; grid-min-column-width: 120px; gap: 10px; width: 300px; height: auto }",
                 R"([ { "name": "grid", "type": "group", "classes": ["grid"],
               "children": [ { "name": "c0", "type": "panel", "size": [10, 30] },
                             { "name": "c1", "type": "panel", "size": [10, 30] },
                             { "name": "c2", "type": "panel", "size": [10, 30] } ] } ])");
    const laid_out two{narrow};
    CHECK(near(two.size("c0"), {145.0f, 30.0f}));
    CHECK(near(two.at("c2"), {0.0f, 40.0f}));
}

TEST_CASE("ui flex layout: a fixed number of grid columns fills the container in a flex column")
{
    const ui::document doc =
        document(".page { display: flex; flex-direction: column; width: 400px; height: 300px } "
                 ".grid { display: grid; grid-columns: 4; row-gap: 5px; padding: 10px } .title { height: 40px }",
                 R"([ { "name": "page", "type": "group", "classes": ["page"],
               "children": [ { "name": "title", "type": "panel", "classes": ["title"] },
                             { "name": "grid", "type": "group", "classes": ["grid"],
                               "children": [ { "name": "c0", "type": "panel", "size": [10, 20] },
                                             { "name": "c1", "type": "panel", "size": [10, 20] },
                                             { "name": "c2", "type": "panel", "size": [10, 20] },
                                             { "name": "c3", "type": "panel", "size": [10, 20] },
                                             { "name": "c4", "type": "panel", "size": [10, 20] } ] } ] } ])");
    const laid_out layout{doc};
    CHECK(near(layout.at("grid"), {0.0f, 40.0f}));
    CHECK(near(layout.size("grid"), {400.0f, 65.0f}));
    CHECK(near(layout.at("c1"), {105.0f, 50.0f}));
    CHECK(near(layout.size("c1"), {95.0f, 20.0f}));
    CHECK(near(layout.at("c4"), {10.0f, 75.0f}));
}

TEST_CASE("ui flex layout: a child positioned absolutely sits at its insets, out of the flow")
{
    const ui::document doc = document(
        ".row { display: flex; width: 300px; height: 100px } .badge { position: absolute; right: 4px; top: 6px; "
        "width: 20px; height: 20px }",
        R"([ { "name": "row", "type": "group", "classes": ["row"],
               "children": [ { "name": "a", "type": "panel", "size": [50, 40] },
                             { "name": "badge", "type": "panel", "classes": ["badge"] },
                             { "name": "b", "type": "panel", "size": [50, 40] } ] } ])");
    const laid_out layout{doc};
    CHECK(near(layout.at("badge"), {276.0f, 6.0f}));
    CHECK(near(layout.at("b"), {50.0f, 0.0f}));
}

TEST_CASE("ui flex layout: a safe-area widget keeps inside the display's safe area and its margin")
{
    const ui::document doc = document(".hud { safe-area: true }",
                                      R"([ { "name": "corner", "type": "panel", "classes": ["hud"], "size": [40, 40] },
                                           { "name": "far", "type": "panel", "classes": ["hud"], "size": [40, 40],
                                             "anchor": "bottom_right", "pivot": "bottom_right" },
                                           { "name": "free", "type": "panel", "size": [40, 40] } ])");
    ui::layout_context context;
    context.safe_area = ui::box_sides{20.0f, 30.0f, 10.0f, 44.0f};
    context.safe_area_margin = 6.0f;
    const laid_out layout{doc, context};
    CHECK(near(layout.at("corner"), {50.0f, 26.0f}));
    CHECK(near(layout.rects.at("far").max, {1280.0f - 36.0f, 720.0f - 16.0f}));
    CHECK(near(layout.at("free"), {0.0f, 0.0f}));
}

TEST_CASE("ui flex layout: the UI's scale turns points into pixels")
{
    const ui::document doc =
        document(".row { display: flex; width: 200px; height: 50px; padding: 5px }",
                 R"([ { "name": "row", "type": "group", "classes": ["row"], "anchor": "center", "pivot": "center",
                        "children": [ { "name": "a", "type": "panel", "size": [40, 40] } ] },
                      { "name": "plain", "type": "panel", "anchor": "bottom_right", "pivot": "bottom_right",
                        "position": [-10, -10], "size": [30, 20] } ])");
    ui::layout_context context;
    context.drawable = math::vec2{1280.0f, 720.0f};
    const laid_out one{doc, context};
    context.scale = 2.0f;
    const laid_out two{doc, context};
    CHECK(near(two.size("row"), one.size("row") * 2.0f));
    CHECK(near(two.size("a"), one.size("a") * 2.0f));
    CHECK(near(two.at("a"), {640.0f - 200.0f + 10.0f, 360.0f - 50.0f + 10.0f}));
    CHECK(near(two.rects.at("plain").max, {1260.0f, 700.0f}));
    CHECK(near(two.size("plain"), {60.0f, 40.0f}));
}

TEST_CASE("ui flex layout: a document without containers is placed as it is without a context")
{
    const ui::document doc = document(
        "",
        R"([ { "name": "view", "type": "panel", "anchor_min": [0.1, 0.1], "anchor_max": [0.9, 0.5], "size": [-8, -8],
               "pivot": "center", "layout": { "direction": "vertical", "spacing": 6, "padding": 3 },
               "children": [ { "name": "r0", "type": "panel", "anchor_min": "top_left", "anchor_max": "top_right",
                               "size": [0, 30] },
                             { "name": "r1", "type": "label", "text": "x", "anchor": "top", "pivot": "top" } ] } ])");
    const std::vector<ui::placed_widget> plain = ui::place_document(doc);
    ui::layout_context context;
    context.drawable = math::vec2{1920.0f, 1080.0f};
    context.measure = [](std::size_t, std::optional<float>, std::optional<float>) -> std::optional<math::vec2>
    { return math::vec2{1.0f, 1.0f}; };
    const std::vector<ui::placed_widget> with_context = ui::place_document(doc, ui::style_document(doc), context);
    REQUIRE(plain.size() == with_context.size());
    for (std::size_t index = 0; index < plain.size(); ++index)
    {
        CHECK(plain[index].rect == with_context[index].rect);
        CHECK_FALSE(with_context[index].in_flow);
    }
}
