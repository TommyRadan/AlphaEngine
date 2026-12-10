// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    ui::stylesheet sheet(const std::string& text)
    {
        std::string error;
        std::optional<ui::stylesheet> parsed = ui::parse_stylesheet(text, error);
        INFO(error);
        REQUIRE(parsed.has_value());
        return *parsed;
    }

    std::string sheet_error(const std::string& text)
    {
        std::string error;
        CHECK_FALSE(ui::parse_stylesheet(text, error).has_value());
        return error;
    }

    ui::document document(const std::string& text)
    {
        std::string error;
        std::optional<ui::document> doc = ui::parse_document(text, error);
        INFO(error);
        REQUIRE(doc.has_value());
        return *doc;
    }

    bool same(const assets::color& a, const assets::color& b)
    {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    }

    // A small tree: a window holding a toolbar holding a button with a caption.
    struct tree
    {
        std::vector<std::string> window_classes{"dialog"};
        std::vector<std::string> toolbar_classes{};
        std::vector<std::string> button_classes{"primary", "large"};
        std::vector<std::string> caption_classes{};
        std::vector<ui::style_node> nodes;

        tree()
        {
            nodes.push_back(ui::style_node{"panel", "window", window_classes, 0, {}, ui::style_node::npos});
            nodes.push_back(ui::style_node{"group", "toolbar", toolbar_classes, 0, {}, 0});
            nodes.push_back(ui::style_node{"panel", "ok", button_classes, ui::widget_state::hover, {}, 1});
            nodes.push_back(ui::style_node{"label", "caption", caption_classes, 0, {}, 2});
        }
    };

    bool matches(const std::string& selector_text, const tree& nodes, std::size_t index)
    {
        const ui::stylesheet parsed = sheet(selector_text + " { opacity: 1 }");
        REQUIRE(parsed.rules.size() == 1);
        return ui::matches(parsed.rules[0].selectors[0], nodes.nodes, index);
    }
} // namespace

TEST_CASE("ui stylesheet: selectors match by type, class, name, state, descendant and child")
{
    const tree nodes;
    CHECK(matches("panel", nodes, 2));
    CHECK_FALSE(matches("label", nodes, 2));
    CHECK(matches("*", nodes, 1));
    CHECK(matches(".primary", nodes, 2));
    CHECK(matches(".primary.large", nodes, 2));
    CHECK_FALSE(matches(".primary.small", nodes, 2));
    CHECK(matches("#ok", nodes, 2));
    CHECK(matches("panel#ok.primary:hover", nodes, 2));
    CHECK_FALSE(matches(".primary:pressed", nodes, 2));
    CHECK(matches(".dialog label", nodes, 3));
    CHECK(matches(".dialog #toolbar panel label", nodes, 3));
    CHECK_FALSE(matches(".dialog > label", nodes, 3));
    CHECK(matches("#ok > label", nodes, 3));
    CHECK(matches(".dialog > group > .primary", nodes, 2));
    CHECK_FALSE(matches("label .dialog", nodes, 0));
    // The descendant combinator looks past a nearer ancestor that matches its compound but not the rest.
    CHECK(matches(".dialog panel label", nodes, 3));
}

TEST_CASE("ui stylesheet: the most specific declaration wins, then the last")
{
    const tree nodes;
    const ui::stylesheet first = sheet(R"(
        #ok { background-color: #ff0000; }
        .primary.large { background-color: #00ff00; border-radius: 4px; }
        panel { background-color: #0000ff; border-radius: 2px; border-width: 1px; }
        .primary { border-width: 3px; }
        .large { border-width: 5px; }
    )");
    const ui::stylesheet second = sheet(".large { border-width: 7px; } .large:hover { border-radius: 9px; }");

    CHECK(ui::selector{}.specificity() == std::array<int, 3>{0, 0, 0});
    CHECK(first.rules[0].selectors[0].specificity() == std::array<int, 3>{1, 0, 0});
    CHECK(first.rules[1].selectors[0].specificity() == std::array<int, 3>{0, 2, 0});

    const ui::stylesheet* sheets[] = {&first, &second};
    const std::vector<ui::computed_style> styles = ui::compute_styles(nodes.nodes, sheets);
    REQUIRE(styles.size() == 4);
    // A name beats two classes, which beat a type.
    REQUIRE(styles[2].background_color.has_value());
    CHECK(same(*styles[2].background_color, assets::color{255, 0, 0, 255}));
    // A class and a state are as specific as two classes: the later sheet wins.
    CHECK(styles[2].border_radius == 9.0f);
    // Equal specificity: the later rule, and the later sheet, win.
    CHECK(styles[2].border_width == 7.0f);
    // The window is only a panel.
    CHECK(styles[0].border_radius == 2.0f);
    CHECK(same(*styles[0].background_color, assets::color{0, 0, 255, 255}));
    // A label is no panel and sets no background.
    CHECK_FALSE(styles[3].background_color.has_value());
}

TEST_CASE("ui stylesheet: text properties inherit and opacity multiplies down the tree")
{
    const tree nodes;
    const ui::stylesheet rules = sheet(R"(
        .dialog { color: #102030; font: "fonts/ui.ttf"; font-size: 20px; opacity: 0.5; padding: 4px;
                  background-color: black; visibility: hidden; }
        .primary { opacity: 0.5; visibility: visible; }
    )");
    const ui::stylesheet* sheets[] = {&rules};
    const std::vector<ui::computed_style> styles = ui::compute_styles(nodes.nodes, sheets);

    CHECK(same(styles[3].color, assets::color{0x10, 0x20, 0x30, 255}));
    CHECK(styles[3].font == "fonts/ui.ttf");
    CHECK(styles[3].font_size == 20.0f);
    // Padding, the background and opacity do not inherit.
    CHECK(styles[1].padding == ui::box_sides{});
    CHECK_FALSE(styles[1].background_color.has_value());
    CHECK(styles[1].opacity == 1.0f);
    CHECK(styles[0].padding == ui::box_sides{4.0f, 4.0f, 4.0f, 4.0f});
    // ... but the opacity a widget is drawn with is its ancestors' times its own.
    CHECK(styles[1].effective_opacity == doctest::Approx(0.5f));
    CHECK(styles[2].effective_opacity == doctest::Approx(0.25f));
    CHECK(styles[3].effective_opacity == doctest::Approx(0.25f));
    // Visibility inherits, and a descendant can show itself again.
    CHECK_FALSE(styles[1].visible);
    CHECK(styles[2].visible);
    CHECK(styles[3].visible);
}

TEST_CASE("ui stylesheet: variables come from :root and a later sheet replaces them")
{
    const tree nodes;
    const ui::stylesheet base = sheet(R"(
        :root { --accent: #3080ff; --radius: 6px; --radius-large: var(--radius); }
        .primary { background-color: var(--accent); border-radius: var(--radius-large);
                   border-color: var(--missing, red); border-width: var(--missing); }
    )");
    const ui::stylesheet theme = sheet(":root { --accent: rgba(255, 128, 0, 0.5); --radius: 12px }");

    const ui::stylesheet* without_theme[] = {&base};
    std::vector<ui::computed_style> styles = ui::compute_styles(nodes.nodes, without_theme);
    CHECK(same(*styles[2].background_color, assets::color{0x30, 0x80, 0xff, 255}));
    CHECK(styles[2].border_radius == 6.0f);
    // A fallback stands in for a variable no sheet declares; with none, the declaration is dropped.
    CHECK(same(*styles[2].border_color, assets::color{255, 0, 0, 255}));
    CHECK(styles[2].border_width == 0.0f);

    const ui::stylesheet* with_theme[] = {&base, &theme};
    styles = ui::compute_styles(nodes.nodes, with_theme);
    CHECK(same(*styles[2].background_color, assets::color{255, 128, 0, 128}));
    CHECK(styles[2].border_radius == 12.0f);
}

TEST_CASE("ui stylesheet: inline declarations win over every rule")
{
    tree nodes;
    const std::vector<ui::declaration> inline_style = {{"border-radius", "1px"}};
    nodes.nodes[2].inline_declarations = inline_style;
    const ui::stylesheet rules = sheet("#ok.primary:hover { border-radius: 30px }");
    const ui::stylesheet* sheets[] = {&rules};
    CHECK(ui::compute_styles(nodes.nodes, sheets)[2].border_radius == 1.0f);
}

TEST_CASE("ui stylesheet: values, comments and colours read")
{
    const ui::stylesheet parsed = sheet(R"(
        /* a comment */ panel /* between */ {
            background-color: #abc; border-color: #abcd; color: white;
            background-image: url("textures/frame.png"); background-slice: 1 2px 3;
            background-tint: rgb(10, 20, 30); padding: 1px 2px;
        }
    )");
    const tree nodes;
    const ui::stylesheet* sheets[] = {&parsed};
    const ui::computed_style style = ui::compute_styles(nodes.nodes, sheets)[0];
    CHECK(same(*style.background_color, assets::color{0xaa, 0xbb, 0xcc, 255}));
    CHECK(same(*style.border_color, assets::color{0xaa, 0xbb, 0xcc, 0xdd}));
    CHECK(style.background_image == "textures/frame.png");
    CHECK(style.background_slice == ui::box_sides{1.0f, 2.0f, 3.0f, 2.0f});
    CHECK(same(style.background_tint, assets::color{10, 20, 30, 255}));
    CHECK(style.padding == ui::box_sides{1.0f, 2.0f, 1.0f, 2.0f});
}

TEST_CASE("ui stylesheet: a malformed sheet says what is wrong")
{
    CHECK(sheet_error("panel { colour: red }").find("unknown property 'colour'") != std::string::npos);
    CHECK(sheet_error("panel { color: blurple }").find("'blurple'") != std::string::npos);
    CHECK(sheet_error("panel:focused { opacity: 1 }").find("':focused' is not a state") != std::string::npos);
    CHECK(sheet_error("panel { opacity: 1").find("'}' is missing") != std::string::npos);
    CHECK(sheet_error(":root { color: red }").find("declares variables") != std::string::npos);
    CHECK(sheet_error("panel { --accent: red }").find("declared in ':root'") != std::string::npos);
    CHECK(sheet_error("> panel { opacity: 1 }").find("'>'") != std::string::npos);
    std::string error;
    CHECK_FALSE(ui::parse_declarations("opacity", error).has_value());
}

TEST_CASE("ui stylesheet: a sheet written and read again is the same")
{
    const ui::stylesheet parsed = sheet(R"(
        .dialog > group #ok.primary:hover:disabled, label { color: var(--text, #fff); }
        :root { --text: #eee; }
        * { opacity: 0.5 }
    )");
    const std::string written = ui::serialize_stylesheet(parsed);
    CHECK(sheet(written) == parsed);
    CHECK(sheet(written).variables.at("--text") == "#eee");
}

TEST_CASE("ui stylesheet: a version 1 document's named styles style it as they did")
{
    // The banner of AlphaSamples' banner plugin: a style per kind, read as class rules.
    const ui::document doc = document(R"({
        "format": "alphaengine.ui", "version": 1,
        "styles": { "banner": { "color": "#141418c0" },
                    "banner_text": { "color": "#f0f0f0ff", "font": "engine:/fonts/DejaVuSans-ascii.ttf",
                                     "font_size": 22.0 } },
        "widgets": [ { "name": "banner", "type": "panel", "anchor": "top", "pivot": "top", "position": [0, 12],
                       "size": [420, 40], "style": "banner",
                       "children": [ { "name": "text", "type": "label", "anchor": "center", "pivot": "center",
                                       "size": [420, 40], "style": "banner_text", "text": "" },
                                     { "name": "plain", "type": "label", "color": "#00ff00" },
                                     { "name": "own", "type": "panel", "style": "banner",
                                       "color": "#ff000080" } ] } ] })");
    const std::vector<ui::placed_widget> placed = ui::place_document(doc);
    REQUIRE(placed.size() == 4);
    CHECK(same(placed[0].color, assets::color{0x14, 0x14, 0x18, 0xc0}));
    CHECK(same(placed[1].color, assets::color{0xf0, 0xf0, 0xf0, 0xff}));
    CHECK(placed[1].font == "engine:/fonts/DejaVuSans-ascii.ttf");
    CHECK(placed[1].font_size == 22.0f);
    // A label the panel's style does not reach stays white in the instantiation's font at 16 pixels.
    CHECK(same(placed[2].color, assets::color{0, 255, 0, 255}));
    CHECK(placed[2].font.empty());
    CHECK(placed[2].font_size == 16.0f);
    // A widget's own colour wins over its style's.
    CHECK(same(placed[3].color, assets::color{255, 0, 0, 0x80}));
    CHECK(ui::widget_classes(doc.widgets[0]) == std::vector<std::string>{"banner"});
}

TEST_CASE("ui stylesheet: a version 2 document's classes, inline style, sheets and rules read and write back")
{
    const ui::document doc = document(R"({
        "format": "alphaengine.ui", "version": 2,
        "stylesheets": [ "ui/theme.uistyle" ],
        "rules": ":root { --gap: 6px } .card { padding: var(--gap); border-radius: 8px } .card label { color: #123456 }",
        "widgets": [ { "name": "card", "type": "panel", "classes": [ "card" ], "size": [200, 100],
                       "inline_style": "border-width: 2px; border-color: #ff0000",
                       "children": [ { "name": "title", "type": "label", "text": "Hi" },
                                     { "name": "fill", "type": "panel", "anchor_min": "top_left",
                                       "anchor_max": "bottom_right", "size": [0, 0] } ] } ] })");
    REQUIRE(doc.stylesheets == std::vector<std::string>{"ui/theme.uistyle"});
    REQUIRE(doc.widgets[0].classes == std::vector<std::string>{"card"});

    const std::string written = ui::serialize_document(doc);
    CHECK(written.find("\"version\": 2") != std::string::npos);
    const ui::document again = document(written);
    CHECK(ui::serialize_document(again) == written);
    CHECK(again.rules == doc.rules);
    CHECK(again.widgets[0].inline_style == doc.widgets[0].inline_style);

    const std::vector<ui::placed_widget> placed = ui::place_document(again);
    CHECK(placed[0].style.border_radius == 8.0f);
    CHECK(placed[0].style.border_width == 2.0f);
    CHECK(same(*placed[0].style.border_color, assets::color{255, 0, 0, 255}));
    CHECK(same(placed[1].color, assets::color{0x12, 0x34, 0x56, 255}));
    // The card's padding insets the rect its children are placed in.
    const ui::rect drawable = ui::drawable_rect(math::vec2{640.0f, 360.0f});
    const ui::rect fill = placed[2].rect.resolve(drawable);
    CHECK(fill.min.x == doctest::Approx(6.0f));
    CHECK(fill.min.y == doctest::Approx(6.0f));
    CHECK(fill.max.x == doctest::Approx(194.0f));
    CHECK(fill.max.y == doctest::Approx(94.0f));
}

TEST_CASE("ui stylesheet: a document's cascade takes its sheets, its rules, then the theme, and classes and states")
{
    const ui::document doc = document(R"({
        "format": "alphaengine.ui", "version": 2,
        "rules": ".button { opacity: 0.5 } .button:disabled { opacity: 0.25 } .accent { border-width: 3px }",
        "widgets": [ { "name": "go", "type": "panel", "classes": [ "button" ] } ] })");
    const ui::stylesheet loaded = sheet(".button { opacity: 0.75; border-radius: 4px }");
    const ui::stylesheet theme = sheet(".button { border-radius: 10px }");
    const ui::stylesheet* sheets[] = {&loaded};

    ui::document_style_sources sources;
    sources.stylesheets = sheets;
    std::vector<ui::computed_style> styles = ui::style_document(doc, sources);
    // The document's rules come after its sheets.
    CHECK(styles[0].opacity == 0.5f);
    CHECK(styles[0].border_radius == 4.0f);

    sources.theme = &theme;
    const std::vector<std::vector<std::string>> classes = {{"button", "accent"}};
    const std::vector<ui::state_flags> states = {ui::widget_state::disabled};
    sources.classes = classes;
    sources.states = states;
    styles = ui::style_document(doc, sources);
    CHECK(styles[0].border_radius == 10.0f);
    CHECK(styles[0].opacity == 0.25f);
    CHECK(styles[0].border_width == 3.0f);
}
