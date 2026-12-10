// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/widgets.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    ui::document document(const std::string& widgets)
    {
        std::string error;
        std::optional<ui::document> doc =
            ui::parse_document(R"({ "format": "alphaengine.ui", "version": 2, "widgets": )" + widgets + " }", error);
        INFO(error);
        REQUIRE(doc.has_value());
        return *doc;
    }

    std::string inline_value(const ui::widget& entry, const std::string& property)
    {
        for (const ui::declaration& item : entry.inline_style)
        {
            if (item.property == property)
            {
                return item.value;
            }
        }
        return {};
    }
} // namespace

TEST_CASE("ui widgets: a value is held to its range and stepped from its minimum")
{
    CHECK(ui::snap_value(5.4f, 0.0f, 10.0f, 1.0f) == 5.0f);
    CHECK(ui::snap_value(5.6f, 0.0f, 10.0f, 1.0f) == 6.0f);
    CHECK(ui::snap_value(-3.0f, 0.0f, 10.0f, 1.0f) == 0.0f);
    CHECK(ui::snap_value(12.0f, 0.0f, 10.0f, 1.0f) == 10.0f);
    CHECK(ui::snap_value(7.3f, 1.0f, 10.0f, 2.0f) == 7.0f);
    // The last step past the top is held to it.
    CHECK(ui::snap_value(9.9f, 1.0f, 10.0f, 2.0f) == 9.0f);
    CHECK(ui::snap_value(0.37f, 0.0f, 1.0f, 0.0f) == doctest::Approx(0.37f));
    CHECK(ui::snap_value(4.0f, 10.0f, 0.0f, 0.0f) == 4.0f);

    CHECK(ui::value_fraction(2.5f, 0.0f, 10.0f) == doctest::Approx(0.25f));
    CHECK(ui::value_fraction(20.0f, 0.0f, 10.0f) == 1.0f);
    CHECK(ui::value_fraction(1.0f, 1.0f, 1.0f) == 0.0f);
}

TEST_CASE("ui widgets: each kind's value is read as the kind holds it")
{
    const ui::document doc = document(R"([
        { "name": "t", "type": "toggle", "value": 0.7 },
        { "name": "s", "type": "slider", "min": 10, "max": 20, "step": 5, "value": 13 },
        { "name": "d", "type": "slider", "min": 10, "max": 20 },
        { "name": "p", "type": "progress_bar", "value": 1.5 } ])");
    CHECK(ui::widget_value(doc.widgets[0]) == 1.0f);
    CHECK(ui::widget_value(doc.widgets[1]) == 15.0f);
    // A slider without a value starts at its minimum.
    CHECK(ui::widget_value(doc.widgets[2]) == 10.0f);
    CHECK(ui::widget_value(doc.widgets[3]) == 1.0f);
    CHECK(ui::is_interactive(ui::widget_kind::slider));
    CHECK_FALSE(ui::is_interactive(ui::widget_kind::progress_bar));
    CHECK_FALSE(ui::is_interactive(ui::widget_kind::panel));
}

TEST_CASE("ui widgets: a document of the widget kinds reads and writes back")
{
    const ui::document doc = document(R"([
        { "name": "go", "type": "button", "text": "Go" },
        { "name": "s", "type": "slider", "min": 0, "max": 100, "step": 10, "value": 40 },
        { "name": "pic", "type": "image", "image": "textures/logo.png" } ])");
    const std::string written = ui::serialize_document(doc);
    std::string error;
    const std::optional<ui::document> again = ui::parse_document(written, error);
    INFO(error);
    REQUIRE(again.has_value());
    CHECK(ui::serialize_document(*again) == written);
    CHECK(doc.widgets[1].step == 10.0f);
    CHECK(doc.widgets[2].image == "textures/logo.png");
    CHECK(ui::kind_from_name("progress_bar") == ui::widget_kind::progress_bar);
    CHECK_FALSE(ui::kind_from_name("knob").has_value());
}

TEST_CASE("ui widgets: each kind is expanded into its named parts")
{
    const ui::document expanded = ui::expand_widgets(document(R"([
        { "name": "go", "type": "button", "text": "Go", "children": [ { "name": "icon", "type": "panel" } ] },
        { "name": "sound", "type": "toggle", "text": "Sound", "value": 1 },
        { "name": "volume", "type": "slider", "min": 0, "max": 10, "value": 2.5 },
        { "name": "load", "type": "progress_bar", "value": 0.75 },
        { "name": "pic", "type": "image", "image": "textures/logo.png" },
        { "name": "quiet", "type": "button" } ])"));

    const ui::widget& button = expanded.widgets[0];
    REQUIRE(button.children.size() == 2);
    CHECK(button.children[0].name == "go/text");
    CHECK(button.children[0].kind == ui::widget_kind::label);
    CHECK(button.children[0].text == "Go");
    CHECK(button.children[0].classes == std::vector<std::string>{"text"});
    // The document's own children come after the parts, painting over them.
    CHECK(button.children[1].name == "icon");

    const ui::widget& toggle = expanded.widgets[1];
    REQUIRE(toggle.children.size() == 2);
    CHECK(toggle.children[0].name == "sound/box");
    REQUIRE(toggle.children[0].children.size() == 1);
    CHECK(toggle.children[0].children[0].name == "sound/check");
    CHECK(toggle.children[1].name == "sound/text");

    const ui::widget& slider = expanded.widgets[2];
    const ui::widget& track = slider.children.at(0);
    CHECK(track.name == "volume/track");
    CHECK(inline_value(track.children.at(0), "width") == "25%");
    CHECK(inline_value(track.children.at(1), "left") == "25%");

    CHECK(inline_value(expanded.widgets[3].children.at(0), "width") == "75%");
    CHECK(inline_value(expanded.widgets[4], "background-image") == "url(\"textures/logo.png\")");
    // A button without text has no text part.
    CHECK(expanded.widgets[5].children.empty());
}

TEST_CASE("ui widgets: setting a value moves its parts, and says whether it changed")
{
    ui::document expanded =
        ui::expand_widgets(document(R"([ { "name": "v", "type": "slider", "min": 0, "max": 4, "step": 1 } ])"));
    ui::widget& slider = expanded.widgets[0];
    CHECK(ui::set_widget_value(slider, 2.8f));
    CHECK(slider.value == 3.0f);
    CHECK(inline_value(slider.children[0].children[0], "width") == "75%");
    CHECK_FALSE(ui::set_widget_value(slider, 3.2f));
    CHECK(ui::set_widget_value(slider, -1.0f));
    CHECK(inline_value(slider.children[0].children[1], "left") == "0%");
}

TEST_CASE("ui widgets: the built-in look lays a slider's thumb out at its value along the track")
{
    const ui::document expanded = ui::expand_widgets(document(R"([
        { "name": "volume", "type": "slider", "min": 0, "max": 10, "value": 2.5, "position": [100, 50],
          "size": [200, 20] },
        { "name": "go", "type": "button", "text": "Go", "position": [100, 100], "size": [80, 30] } ])"));
    CHECK_FALSE(ui::default_widget_stylesheet().rules.empty());

    ui::layout_context context;
    context.drawable = math::vec2{1280.0f, 720.0f};
    context.measure = [](std::size_t, std::optional<float>, std::optional<float>) -> std::optional<math::vec2>
    { return std::nullopt; };
    const std::vector<ui::placed_widget> placed = ui::place_document(expanded, ui::style_document(expanded), context);
    const ui::rect drawable = ui::drawable_rect(context.drawable);
    const auto rect_of = [&](const std::string& name)
    {
        for (const ui::placed_widget& entry : placed)
        {
            if (entry.source->name == name)
            {
                return entry.rect.resolve(drawable);
            }
        }
        FAIL("no widget " << name);
        return ui::rect{};
    };
    const ui::rect track = rect_of("volume/track");
    const ui::rect thumb = rect_of("volume/thumb");
    const ui::rect fill = rect_of("volume/fill");
    // The track fills the slider's width, centred across its height.
    CHECK(track.min.x == doctest::Approx(100.0f));
    CHECK(track.size().x == doctest::Approx(200.0f));
    CHECK(track.min.y == doctest::Approx(57.0f));
    CHECK(fill.size().x == doctest::Approx(50.0f));
    CHECK((thumb.min.x + thumb.size().x * 0.5f) == doctest::Approx(150.0f));
    CHECK((thumb.min.y + thumb.size().y * 0.5f) == doctest::Approx(60.0f));

    // A button's text sits in its middle (measured here as nothing, so a point).
    const ui::rect text = rect_of("go/text");
    CHECK((text.min.x + text.size().x * 0.5f) == doctest::Approx(140.0f));
    // A button takes the built-in fill.
    for (const ui::placed_widget& entry : placed)
    {
        if (entry.source->name == "go")
        {
            CHECK(entry.color.r == 0x3c);
            CHECK(entry.style.border_radius == 4.0f);
        }
    }
}
