// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    bool near(const math::vec2& a, const math::vec2& b)
    {
        return std::abs(a.x - b.x) < 1e-3f && std::abs(a.y - b.y) < 1e-3f;
    }

    // A UI document of the sample games' content, copied into the test fixtures (tests/fixtures/sample_content/ui/).
    std::filesystem::path sample_ui_path(const char* name)
    {
        return std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "sample_content" / "ui" / name;
    }

    ui::document parse(const std::string& text)
    {
        std::string error;
        const std::optional<ui::document> doc = ui::parse_document(text, error);
        INFO(error);
        REQUIRE(doc.has_value());
        return *doc;
    }

    std::string parse_error(const std::string& text)
    {
        std::string error;
        CHECK_FALSE(ui::parse_document(text, error).has_value());
        return error;
    }

    const std::string header = R"("format": "alphaengine.ui", "version": 1)";
} // namespace

TEST_CASE("ui document: a composed rect resolves where the child resolves inside its resolved parent")
{
    const ui::layout_rect parents[] = {
        ui::layout_rect::anchored(ui::anchor::bottom_right, ui::anchor::bottom_right, {-12.0f, -12.0f}, {56.0f, 32.0f}),
        ui::layout_rect::stretched(ui::anchor::top_left, ui::anchor::bottom_right, {10.0f, 20.0f}, {30.0f, 5.0f}),
        ui::layout_rect{{0.25f, 0.1f}, {0.75f, 0.1f}, {0.3f, 0.6f}, {7.0f, -3.0f}, {40.0f, 90.0f}, 0.0f},
    };
    const ui::layout_rect children[] = {
        ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, {0.0f, 0.0f}, {20.0f, 10.0f}),
        ui::layout_rect::stretched(ui::anchor::left, ui::anchor::bottom_right, {2.0f, 3.0f}, {4.0f, 1.0f}),
        ui::layout_rect{{0.1f, 0.9f}, {0.6f, 1.0f}, {0.2f, 0.7f}, {-5.0f, 6.0f}, {11.0f, 13.0f}, 0.0f},
    };
    const math::vec2 drawables[] = {{640.0f, 360.0f}, {1920.0f, 1080.0f}, {333.0f, 777.0f}};
    for (const ui::layout_rect& parent : parents)
    {
        for (const ui::layout_rect& child : children)
        {
            const ui::layout_rect composed = ui::compose(parent, child);
            for (const math::vec2& size : drawables)
            {
                const ui::rect drawable = ui::drawable_rect(size);
                const ui::rect expected = child.resolve(parent.resolve(drawable));
                const ui::rect actual = composed.resolve(drawable);
                CHECK(near(actual.min, expected.min));
                CHECK(near(actual.max, expected.max));
            }
        }
    }
}

TEST_CASE("ui document: parses widgets, anchors, styles and children")
{
    const ui::document doc = parse("{" + header + R"(,
        "styles": { "button": { "color": "#141418a0", "font_size": 18 } },
        "widgets": [
            { "name": "quit", "type": "panel", "style": "button", "anchor": "bottom_right", "pivot": "bottom_right",
              "position": [-12, -12], "size": [56, 32],
              "children": [ { "name": "caption", "type": "label", "anchor": "center", "pivot": "center",
                              "text": "Esc", "font": "fonts/ui.ttf" } ] },
            { "name": "fill", "type": "group", "anchor_min": [0, 0], "anchor_max": "bottom_right" }
        ] })");

    REQUIRE(doc.widgets.size() == 2);
    const ui::widget& quit = doc.widgets[0];
    CHECK(quit.kind == ui::widget_kind::panel);
    CHECK(quit.rect.anchor_min == ui::anchor::bottom_right);
    CHECK(quit.rect.anchor_max == ui::anchor::bottom_right);
    CHECK(quit.rect.position == math::vec2{-12.0f, -12.0f});
    CHECK(quit.rect.size == math::vec2{56.0f, 32.0f});
    REQUIRE(quit.children.size() == 1);
    CHECK(quit.children[0].kind == ui::widget_kind::label);
    CHECK(quit.children[0].text == "Esc");
    CHECK(doc.widgets[1].rect.anchor_max == ui::anchor::bottom_right);
    CHECK(doc.widgets[1].rect.size == math::vec2{100.0f, 100.0f});

    CHECK(ui::find_widget(doc, "caption") == &quit.children[0]);
    CHECK(ui::find_widget(doc, "nothing") == nullptr);
    CHECK(ui::widget_at(doc, {0, 0}) == &quit.children[0]);
    CHECK(ui::widget_at(doc, {0, 1}) == nullptr);

    const std::vector<ui::placed_widget> placed = ui::place_document(doc);
    REQUIRE(placed.size() == 3);
    CHECK(placed[0].source == &quit);
    CHECK(placed[0].color.a == 0xa0);
    CHECK(placed[1].parent == 0);
    // A named style's text properties are a label's: the panel draws no text, and its label takes none of them.
    CHECK(placed[1].font_size == 16.0f);
    CHECK(placed[1].font == "fonts/ui.ttf");
    // The caption at the button's centre, as the button resolves on a 640 x 360 drawable.
    CHECK(near(placed[1].rect.resolved_pivot(ui::drawable_rect({640.0f, 360.0f})), {600.0f, 332.0f}));
    CHECK(placed[2].parent == ui::placed_widget::npos);
}

TEST_CASE("ui document: a document written and read again is the same")
{
    const ui::document doc = parse("{" + header + R"(,
        "styles": { "row": { "color": "#102030" } },
        "widgets": [
            { "name": "view", "type": "panel", "anchor": [0.25, 0.5], "pivot": "center", "clip_children": true,
              "size": [240, 200], "rotation": 0.5,
              "children": [ { "name": "content", "type": "group", "anchor_min": "top_left",
                              "anchor_max": "bottom_right", "size": [0, 0],
                              "layout": { "direction": "vertical", "spacing": 8, "padding": 2 },
                              "children": [ { "name": "row", "type": "panel", "style": "row" } ] } ] }
        ] })");

    const std::string written = ui::serialize_document(doc);
    const ui::document again = parse(written);
    CHECK(ui::serialize_document(again) == written);
    const ui::widget* content = ui::find_widget(again, "content");
    REQUIRE(content != nullptr);
    CHECK(content->layout.direction == ui::layout_direction::vertical);
    CHECK(content->layout.spacing == 8.0f);
    CHECK(content->layout.padding == 2.0f);
    CHECK(again.widgets[0].clip_children);
    CHECK(again.widgets[0].rect.rotation == 0.5f);
    CHECK(again.widgets[0].rect.anchor_min == math::vec2{0.25f, 0.5f});
    CHECK(again.styles.at("row").color->r == 0x10);
}

TEST_CASE("ui document: a label's text key reads and writes beside its text")
{
    const ui::document doc = parse("{" + header + R"(,
        "widgets": [ { "name": "title", "type": "label", "text": "Start", "text_key": "menu.start" },
                     { "name": "plain", "type": "label", "text": "Fixed" } ] })");
    REQUIRE(doc.widgets.size() == 2);
    CHECK(doc.widgets[0].text == "Start");
    CHECK(doc.widgets[0].text_key == "menu.start");
    CHECK(doc.widgets[1].text_key.empty());

    const std::string written = ui::serialize_document(doc);
    CHECK(written.find("\"text_key\": \"menu.start\"") != std::string::npos);
    CHECK(parse(written).widgets[0].text_key == "menu.start");
    // A label with no key writes none.
    CHECK(written.find("text_key") == written.rfind("text_key"));
}

TEST_CASE("ui document: a widget's accessible name and description read and write")
{
    const ui::document doc = parse("{" + header + R"(,
        "widgets": [ { "name": "volume", "type": "slider", "accessible_name": "Volume",
                       "accessible_description": "How loud the game plays" },
                     { "name": "plain", "type": "button", "text": "OK" } ] })");
    REQUIRE(doc.widgets.size() == 2);
    CHECK(doc.widgets[0].accessible_name == "Volume");
    CHECK(doc.widgets[0].accessible_description == "How loud the game plays");
    CHECK(doc.widgets[1].accessible_name.empty());

    const std::string written = ui::serialize_document(doc);
    const ui::document again = parse(written);
    CHECK(again.widgets[0].accessible_name == "Volume");
    CHECK(again.widgets[0].accessible_description == "How loud the game plays");
    // A widget with neither writes neither.
    CHECK(written.find("accessible_name") == written.rfind("accessible_name"));
}

TEST_CASE("ui document: a vertical layout stacks the children and a clip reaches every descendant")
{
    const ui::document doc = parse("{" + header + R"(,
        "widgets": [
            { "name": "viewport", "type": "panel", "anchor": "center", "pivot": "center", "size": [240, 200],
              "clip_children": true,
              "children": [ { "name": "content", "type": "group", "anchor_min": "top_left",
                              "anchor_max": "bottom_right", "size": [0, 0],
                              "layout": { "direction": "vertical", "spacing": 8 },
                              "children": [
                                  { "name": "a", "type": "panel", "anchor": "center", "pivot": "center",
                                    "position": [0, 500], "size": [280, 36] },
                                  { "name": "b", "type": "panel", "anchor": "center", "pivot": "center",
                                    "size": [280, 36] } ] } ] }
        ] })");

    const std::vector<ui::placed_widget> placed = ui::place_document(doc);
    REQUIRE(placed.size() == 4);
    const ui::rect drawable = ui::drawable_rect({640.0f, 360.0f});
    // The viewport spans 200..440 by 80..280; the rows start at its top, a pitch of 44 apart, centred across it.
    const ui::rect a = placed[2].rect.resolve(drawable);
    const ui::rect b = placed[3].rect.resolve(drawable);
    CHECK(near(a.min, {180.0f, 80.0f}));
    CHECK(near(a.max, {460.0f, 116.0f}));
    CHECK(near(b.min, {180.0f, 124.0f}));
    CHECK_FALSE(placed[0].clip.has_value());
    REQUIRE(placed[2].clip.has_value());
    CHECK(near(placed[3].clip->resolve(drawable).min, {200.0f, 80.0f}));
    CHECK(near(placed[3].clip->resolve(drawable).max, {440.0f, 280.0f}));
}

TEST_CASE("ui document: a malformed document says what is wrong")
{
    CHECK(parse_error("[").find("not JSON") != std::string::npos);
    CHECK(parse_error(R"({"format": "other", "version": 1})").find("format") != std::string::npos);
    CHECK(parse_error("{" + header + R"(, "widgets": [ { "name": "a", "type": "panel", "colour": "#fff" } ] })")
              .find("unknown key 'colour'") != std::string::npos);
    CHECK(parse_error("{" + header + R"(, "widgets": [ { "name": "a", "type": "knob" } ] })").find("type") !=
          std::string::npos);
    CHECK(parse_error("{" + header +
                      R"(, "widgets": [ { "name": "a", "type": "panel" }, { "name": "a", "type": "group" } ] })")
              .find("two widgets are named 'a'") != std::string::npos);
    CHECK(parse_error("{" + header + R"(, "widgets": [ { "name": "a", "type": "panel", "style": "x" } ] })")
              .find("style 'x'") != std::string::npos);
    CHECK(parse_error("{" + header + R"(, "widgets": [ { "name": "a", "type": "panel", "color": "red" } ] })")
              .find("colour") != std::string::npos);
    CHECK(parse_error(
              "{" + header +
              R"(, "widgets": [ { "name": "a", "type": "label", "anchor_min": [0, 0], "anchor_max": [1, 1] } ] })")
              .find("label") != std::string::npos);
}

TEST_CASE("ui document: colours read and write as hex")
{
    CHECK(ui::color_to_hex({20, 20, 24, 160}) == "#141418a0");
    const std::optional<assets::color> opaque = ui::color_from_hex("#C83C32");
    REQUIRE(opaque.has_value());
    CHECK(opaque->r == 200);
    CHECK(opaque->g == 60);
    CHECK(opaque->b == 50);
    CHECK(opaque->a == 255);
    CHECK_FALSE(ui::color_from_hex("#12345").has_value());
    CHECK_FALSE(ui::color_from_hex("#gg0000").has_value());
}

TEST_CASE("ui document: the sample content's UI documents read, and write back as version 2 with nothing else changed")
{
    for (const char* name : {"quit_button.ui.json", "scroll_view.ui.json"})
    {
        INFO(name);
        // A save writes LF line endings; git may check the file out with CRLF.
        std::string text = tests::read_file(sample_ui_path(name));
        std::erase(text, '\r');
        const ui::document doc = parse(text);
        const std::string version_1 = "\"version\": 1,";
        const std::size_t version = text.find(version_1);
        REQUIRE(version != std::string::npos);
        text.replace(version, version_1.size(), "\"version\": 2,");
        CHECK(ui::serialize_document(doc) == text);
    }
}

namespace
{
    // Whether @p a and @p b place a widget at the same pixels on every drawable, and turn it about the same point.
    bool same_place(const ui::layout_rect& a, const ui::layout_rect& b)
    {
        for (const math::vec2 size :
             {math::vec2{640.0f, 360.0f}, math::vec2{1920.0f, 1080.0f}, math::vec2{1080.0f, 1920.0f}})
        {
            const ui::rect drawable = ui::drawable_rect(size);
            if (!near(a.resolve(drawable).min, b.resolve(drawable).min) ||
                !near(a.resolve(drawable).max, b.resolve(drawable).max) ||
                !near(a.resolved_pivot(drawable), b.resolved_pivot(drawable)))
            {
                return false;
            }
        }
        return true;
    }

    bool same_color(const assets::color& a, const assets::color& b)
    {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    }

    ui::document content_document(const char* name)
    {
        return parse(tests::read_file(sample_ui_path(name)));
    }
} // namespace

TEST_CASE("ui document: the quit button lays out where its script placed it in code")
{
    const ui::document doc = content_document("quit_button.ui.json");
    const std::vector<ui::placed_widget> placed = ui::place_document(doc);
    REQUIRE(placed.size() == 2);

    // A 56 x 32 panel 12 pixels in from the bottom-right corner, and its caption centred on it.
    CHECK(placed[0].source->name == "quit_button");
    CHECK(same_place(placed[0].rect,
                     ui::layout_rect::anchored(
                         ui::anchor::bottom_right, ui::anchor::bottom_right, {-12.0f, -12.0f}, {56.0f, 32.0f})));
    CHECK(same_color(placed[0].color, {20, 20, 24, 160}));
    CHECK(placed[1].source->name == "caption");
    CHECK(placed[1].source->kind == ui::widget_kind::label);
    CHECK(placed[1].source->text == "Esc");
    CHECK(placed[1].font_size == 18.0f);
    CHECK(placed[1].font.empty());
    const ui::layout_rect caption = placed[1].rect;
    CHECK(caption.anchor_min == ui::anchor::bottom_right);
    CHECK(caption.anchor_max == ui::anchor::bottom_right);
    CHECK(caption.pivot == ui::anchor::center);
    CHECK(near(caption.position, {-40.0f, -28.0f}));
}

TEST_CASE("ui document: the scroll view lays out where its script placed it in code")
{
    const ui::document doc = content_document("scroll_view.ui.json");
    const std::vector<ui::placed_widget> placed = ui::place_document(doc);
    REQUIRE(placed.size() == 13);

    const ui::layout_rect viewport =
        ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, {0.0f, 0.0f}, {240.0f, 200.0f});
    CHECK(placed[0].source->name == "frame");
    CHECK(
        same_place(placed[0].rect,
                   ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, {0.0f, 0.0f}, {248.0f, 208.0f})));
    CHECK(same_color(placed[0].color, {70, 70, 80, 255}));
    CHECK_FALSE(placed[0].clip.has_value());
    CHECK(placed[1].source->name == "viewport");
    CHECK(same_place(placed[1].rect, viewport));
    CHECK(same_color(placed[1].color, {16, 16, 20, 255}));
    CHECK_FALSE(placed[1].clip.has_value());
    CHECK(placed[2].source->name == "content");

    // Ten rows down a hue wheel, 280 x 36, their tops 44 pixels apart from the viewport's top, each clipped to the
    // viewport.
    for (int index = 0; index < 10; ++index)
    {
        INFO(index);
        const ui::placed_widget& row = placed[3 + static_cast<std::size_t>(index)];
        CHECK(row.source->name == "row_" + std::to_string(index));
        CHECK(same_place(row.rect,
                         ui::layout_rect::anchored(ui::anchor::center,
                                                   ui::anchor::top,
                                                   {0.0f, -100.0f + 44.0f * static_cast<float>(index)},
                                                   {280.0f, 36.0f})));
        REQUIRE(row.clip.has_value());
        CHECK(same_place(*row.clip, viewport));
        const double hue = index / 10.0;
        const auto channel = [hue](double offset)
        {
            const double value = 0.5 + 0.5 * std::cos(2.0 * 3.14159265358979323846 * (hue + offset));
            return static_cast<std::uint8_t>(std::floor(40.0 + 200.0 * value + 0.5));
        };
        CHECK(same_color(row.color, {channel(0.0), channel(1.0 / 3.0), channel(2.0 / 3.0), 255}));
    }
}
