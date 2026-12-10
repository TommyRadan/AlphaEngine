// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <core/math/easing.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/transitions.hpp>
#include <rendering_engine/ui/widget_transform.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    constexpr float pi = 3.14159265358979f;

    // The style one panel takes from @p text.
    ui::computed_style style_of(const std::string& text)
    {
        std::string error;
        const std::optional<ui::stylesheet> parsed = ui::parse_stylesheet("panel { " + text + " }", error);
        INFO(error);
        REQUIRE(parsed.has_value());
        const std::vector<std::string> classes;
        const std::vector<ui::style_node> nodes = {
            ui::style_node{"panel", "box", classes, 0, {}, ui::style_node::npos}};
        const ui::stylesheet* sheets[] = {&*parsed};
        return ui::compute_styles(nodes, sheets).front();
    }

    ui::computed_style with_opacity(float opacity, const std::string& transition)
    {
        ui::computed_style style = style_of("transition: " + transition + ";");
        style.opacity = opacity;
        return style;
    }
} // namespace

TEST_CASE("ui transitions: transitions and the transform are read from a stylesheet")
{
    const ui::computed_style style =
        style_of("transition: opacity 0.2s ease-in, transform 150ms out-back 0.05s; translate: 10px -4px; "
                 "scale: 1.5; rotate: 90deg;");
    REQUIRE(style.transitions.size() == 2);
    CHECK(style.transitions[0].property == "opacity");
    CHECK(style.transitions[0].duration == doctest::Approx(0.2f));
    CHECK(style.transitions[0].curve == math::easing::in_cubic);
    CHECK(style.transitions[0].delay == 0.0f);
    CHECK(style.transitions[1].property == "transform");
    CHECK(style.transitions[1].duration == doctest::Approx(0.15f));
    CHECK(style.transitions[1].curve == math::easing::out_back);
    CHECK(style.transitions[1].delay == doctest::Approx(0.05f));
    CHECK(style.translate_x == 10.0f);
    CHECK(style.translate_y == -4.0f);
    CHECK(style.scale_x == 1.5f);
    CHECK(style.scale_y == 1.5f);
    CHECK(style.rotate == doctest::Approx(pi / 2.0f));
    CHECK(style_of("rotate: 0.5turn;").rotate == doctest::Approx(pi));
    CHECK(style_of("scale: 2 0.5;").scale_y == 0.5f);

    // A value these properties do not take is an error of the sheet, naming it.
    for (const char* bad : {"transition: font 1s;", "transition: opacity fast;", "rotate: 45;", "scale: 1 2 3;"})
    {
        CAPTURE(bad);
        std::string error;
        CHECK_FALSE(ui::parse_stylesheet(std::string{"panel { "} + bad + " }", error).has_value());
        CHECK(error.find("is not a value") != std::string::npos);
    }
    CHECK(ui::transition_for(style, "rotate") == &style.transitions[1]);
    CHECK(ui::transition_for(style, "color") == nullptr);
}

TEST_CASE("ui transitions: a transitioned value eases along its curve over its duration")
{
    for (const math::easing curve :
         {math::easing::linear, math::easing::in_quad, math::easing::out_cubic, math::easing::in_out_sine})
    {
        CAPTURE(math::easing_name(curve));
        ui::computed_style from = with_opacity(1.0f, "opacity 2s linear");
        ui::computed_style to = from;
        to.opacity = 0.0f;
        to.transitions[0].curve = curve;
        ui::style_transitions transitions;
        transitions.retarget(from, from, to);
        REQUIRE(transitions.active());
        CHECK(transitions.sample(to).opacity == doctest::Approx(1.0f));
        for (const float time : {0.5f, 1.0f, 1.5f})
        {
            ui::style_transitions at = transitions;
            at.advance(time);
            CHECK(at.sample(to).opacity == doctest::Approx(1.0f - math::ease(curve, time / 2.0f)));
        }
        transitions.advance(2.0f);
        CHECK_FALSE(transitions.active());
        CHECK(transitions.sample(to).opacity == 0.0f);
    }

    // A delay holds the value where it started.
    ui::computed_style from = with_opacity(1.0f, "opacity 1s linear 0.5s");
    ui::computed_style to = from;
    to.opacity = 0.0f;
    ui::style_transitions delayed;
    delayed.retarget(from, from, to);
    delayed.advance(0.4f);
    CHECK(delayed.sample(to).opacity == doctest::Approx(1.0f));
    delayed.advance(0.6f);
    CHECK(delayed.sample(to).opacity == doctest::Approx(0.5f));

    // A colour, a box and the transform ease channel by channel.
    ui::computed_style plain = style_of("transition: all 1s linear;");
    ui::computed_style moved = plain;
    moved.color = assets::color{0, 0, 0, 255};
    moved.padding = ui::box_sides{10.0f, 20.0f, 30.0f, 40.0f};
    moved.translate_x = 100.0f;
    moved.rotate = 1.0f;
    ui::style_transitions all;
    all.retarget(plain, plain, moved);
    CHECK(all.moves_layout());
    all.advance(0.5f);
    const ui::computed_style half = all.sample(moved);
    CHECK(half.color.r == 128);
    CHECK(half.padding.left == doctest::Approx(20.0f));
    CHECK(half.translate_x == doctest::Approx(50.0f));
    CHECK(half.rotate == doctest::Approx(0.5f));

    // A property no transition names jumps.
    ui::computed_style none = style_of("transition: color 1s;");
    ui::computed_style faded = none;
    faded.opacity = 0.25f;
    ui::style_transitions jump;
    jump.retarget(none, none, faded);
    CHECK_FALSE(jump.active());
    CHECK(jump.sample(faded).opacity == 0.25f);
}

TEST_CASE("ui transitions: an interrupted transition reverses from its current value")
{
    const ui::computed_style shown = with_opacity(1.0f, "opacity 1s linear");
    ui::computed_style hovered = shown;
    hovered.opacity = 0.0f;

    ui::style_transitions transitions;
    transitions.retarget(shown, shown, hovered);
    transitions.advance(0.4f);
    const ui::computed_style midway = transitions.sample(hovered);
    CHECK(midway.opacity == doctest::Approx(0.6f));

    // Back to where it started: from the value shown, in the share of the duration it had run.
    transitions.retarget(midway, hovered, shown);
    CHECK(transitions.sample(shown).opacity == doctest::Approx(0.6f));
    transitions.advance(0.2f);
    CHECK(transitions.sample(shown).opacity == doctest::Approx(0.8f));
    transitions.advance(0.2f);
    CHECK_FALSE(transitions.active());
    CHECK(transitions.sample(shown).opacity == 1.0f);

    // Elsewhere: from the value shown, over the whole duration.
    ui::style_transitions elsewhere;
    elsewhere.retarget(shown, shown, hovered);
    elsewhere.advance(0.5f);
    ui::computed_style third = shown;
    third.opacity = 0.75f;
    elsewhere.retarget(elsewhere.sample(hovered), hovered, third);
    CHECK(elsewhere.sample(third).opacity == doctest::Approx(0.5f));
    elsewhere.advance(0.5f);
    CHECK(elsewhere.sample(third).opacity == doctest::Approx(0.625f));

    // Finishing shows every target at once.
    elsewhere.finish();
    CHECK(elsewhere.sample(third).opacity == 0.75f);
}

TEST_CASE("ui transitions: the transform moves a widget's rect about its pivot, its children with it")
{
    const math::vec2 drawable{800.0f, 600.0f};
    ui::computed_style turned;
    turned.translate_x = 10.0f;
    turned.scale_x = 2.0f;
    turned.scale_y = 2.0f;
    turned.rotate = pi / 2.0f;

    ui::widget parent_widget;
    ui::widget child_widget;
    std::vector<ui::placed_widget> placed(3);
    // A 100 x 50 panel centred on (200, 100).
    placed[0].source = &parent_widget;
    placed[0].rect =
        ui::layout_rect::anchored(ui::anchor::top_left, ui::anchor::center, {200.0f, 100.0f}, {100.0f, 50.0f});
    placed[0].style = turned;
    // A child whose top-left corner is the parent's.
    placed[1].source = &child_widget;
    placed[1].parent = 0;
    placed[1].rect =
        ui::layout_rect::anchored(ui::anchor::top_left, ui::anchor::top_left, {150.0f, 75.0f}, {20.0f, 10.0f});
    // A widget with no transform on it or above it keeps its rect exactly.
    placed[2].source = &child_widget;
    placed[2].rect = ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, {5.0f, 5.0f}, {30.0f, 30.0f});
    const ui::layout_rect untouched = placed[2].rect;

    std::vector<ui::affine_2d> maps;
    ui::apply_widget_transforms(placed, drawable, 2.0f, &maps);
    // The parent: moved by 10 points (20 pixels), twice as large, turned a quarter.
    CHECK(placed[0].rect.position.x == doctest::Approx(220.0f));
    CHECK(placed[0].rect.position.y == doctest::Approx(100.0f));
    CHECK(placed[0].rect.size.x == doctest::Approx(200.0f));
    CHECK(placed[0].rect.size.y == doctest::Approx(100.0f));
    CHECK(placed[0].rect.rotation == doctest::Approx(pi / 2.0f));
    // The child's corner, 50 left and 25 above the parent's centre, turns and doubles with it: 50 right, 100 up.
    const ui::rect drawable_rect = ui::drawable_rect(drawable);
    const math::vec2 child_pivot = placed[1].rect.resolved_pivot(drawable_rect);
    CHECK(child_pivot.x == doctest::Approx(220.0f + 50.0f));
    CHECK(child_pivot.y == doctest::Approx(100.0f - 100.0f));
    CHECK(placed[1].rect.size.x == doctest::Approx(40.0f));
    CHECK(placed[1].rect.rotation == doctest::Approx(pi / 2.0f));
    CHECK(maps[1].a == doctest::Approx(maps[0].a));
    CHECK(placed[2].rect == untouched);
    CHECK(maps[2].is_identity());
}
