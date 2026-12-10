// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/ui/gradient.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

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

    ui::style_gradient background(const std::string& value)
    {
        const ui::computed_style style = style_of("background-image: " + value + ";");
        REQUIRE(style.background_gradient.has_value());
        return *style.background_gradient;
    }

    std::vector<float> positions(const ui::style_gradient& gradient)
    {
        std::vector<float> out;
        for (const ui::gradient_stop& stop : gradient.stops)
        {
            out.push_back(stop.position);
        }
        return out;
    }

    bool same(const assets::color& a, const assets::color& b)
    {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    }
} // namespace

TEST_CASE("ui gradient: gradients are read from a stylesheet, their stops placed as CSS places them")
{
    const ui::style_gradient plain = background("linear-gradient(red, blue)");
    CHECK(plain.kind == ui::style_gradient::shape::linear);
    CHECK(plain.angle == doctest::Approx(pi));
    CHECK(positions(plain) == std::vector<float>{0.0f, 1.0f});
    CHECK(same(plain.stops[0].color, assets::color{255, 0, 0, 255}));

    CHECK(background("linear-gradient(to right, red, blue)").angle == doctest::Approx(pi / 2.0f));
    CHECK(background("linear-gradient(to top left, red, blue)").angle == doctest::Approx(7.0f * pi / 4.0f));
    CHECK(background("linear-gradient(45deg, red, blue)").angle == doctest::Approx(pi / 4.0f));
    CHECK(background("linear-gradient(-0.25turn, red, blue)").angle == doctest::Approx(3.0f * pi / 2.0f));

    // Unplaced stops spread evenly between their neighbours; a stop before the one ahead of it moves up to it.
    const ui::style_gradient spread =
        background("linear-gradient(red, rgba(0, 255, 0, 0.5) 40%, white, black, blue 20%)");
    REQUIRE(spread.stops.size() == 5);
    const std::vector<float> placed = positions(spread);
    CHECK(placed[0] == 0.0f);
    CHECK(placed[1] == doctest::Approx(0.4f));
    CHECK(placed[2] == doctest::Approx(0.4f));
    CHECK(placed[3] == doctest::Approx(0.4f));
    CHECK(placed[4] == doctest::Approx(0.4f));
    CHECK(spread.stops[1].color.a == 128);
    CHECK(positions(background("linear-gradient(red, white, black 50%, blue)")) ==
          std::vector<float>{0.0f, 0.25f, 0.5f, 1.0f});

    const ui::style_gradient round = background("radial-gradient(circle at 25% top, white 10%, black)");
    CHECK(round.kind == ui::style_gradient::shape::radial);
    CHECK(round.circle);
    CHECK(round.center_x == doctest::Approx(0.25f));
    CHECK(round.center_y == 0.0f);
    CHECK_FALSE(background("radial-gradient(white, black)").circle);

    // A gradient and an image each stand in place of the other; a border and text take gradients of their own.
    const ui::computed_style both = style_of("background-image: url(a.png); background-image: linear-gradient(red, "
                                             "blue); border-image: radial-gradient(red, blue); text-gradient: "
                                             "linear-gradient(to right, white, gray);");
    CHECK(both.background_image.empty());
    CHECK(both.background_gradient.has_value());
    CHECK(both.border_gradient->kind == ui::style_gradient::shape::radial);
    CHECK(both.text_gradient.has_value());
    CHECK_FALSE(style_of("background-image: linear-gradient(red, blue); background-image: url(a.png);")
                    .background_gradient.has_value());

    for (const char* bad : {"background-image: linear-gradient(red);",
                            "background-image: linear-gradient(to middle, red, blue);",
                            "background-image: linear-gradient(red, bleu);",
                            "background-image: radial-gradient(square, red, blue);",
                            "text-gradient: red;"})
    {
        CAPTURE(bad);
        std::string error;
        CHECK_FALSE(ui::parse_stylesheet(std::string{"panel { "} + bad + " }", error).has_value());
    }
}

TEST_CASE("ui gradient: a gradient is sampled between its stops, as its ramp and the shader sample it")
{
    const ui::style_gradient gradient = background("linear-gradient(black, white 50%, rgba(255, 0, 0, 0))");
    CHECK(same(ui::sample_gradient(gradient, -1.0f), assets::color{0, 0, 0, 255}));
    CHECK(same(ui::sample_gradient(gradient, 0.25f), assets::color{128, 128, 128, 255}));
    CHECK(same(ui::sample_gradient(gradient, 0.5f), assets::color{255, 255, 255, 255}));
    CHECK(same(ui::sample_gradient(gradient, 0.75f), assets::color{255, 128, 128, 128}));
    CHECK(same(ui::sample_gradient(gradient, 2.0f), assets::color{255, 0, 0, 0}));

    const std::vector<assets::color> ramp = ui::bake_gradient_ramp(gradient);
    REQUIRE(ramp.size() == ui::gradient_ramp_width);
    CHECK(same(ramp.front(), assets::color{0, 0, 0, 255}));
    CHECK(same(ramp.back(), assets::color{255, 0, 0, 0}));
    CHECK(same(ramp[51], ui::sample_gradient(gradient, 51.0f / 255.0f)));
}

TEST_CASE("ui gradient: a box's corners fall at the ends of its gradient, whatever its proportions")
{
    const math::vec2 half{100.0f, 25.0f};
    const ui::style_gradient right = background("linear-gradient(to right, red, blue)");
    CHECK(ui::gradient_coordinate(right, {-100.0f, 0.0f}, half) == doctest::Approx(0.0f));
    CHECK(ui::gradient_coordinate(right, {0.0f, 25.0f}, half) == doctest::Approx(0.5f));
    CHECK(ui::gradient_coordinate(right, {100.0f, -25.0f}, half) == doctest::Approx(1.0f));
    const ui::style_gradient down = background("linear-gradient(red, blue)");
    CHECK(ui::gradient_coordinate(down, {60.0f, -25.0f}, half) == doctest::Approx(0.0f));
    CHECK(ui::gradient_coordinate(down, {-60.0f, 25.0f}, half) == doctest::Approx(1.0f));
    // At an angle the gradient line is as long as the box measures across it: the corners are its ends.
    const ui::style_gradient slanted = background("linear-gradient(60deg, red, blue)");
    CHECK(ui::gradient_coordinate(slanted, {-100.0f, 25.0f}, half) == doctest::Approx(0.0f));
    CHECK(ui::gradient_coordinate(slanted, {100.0f, -25.0f}, half) == doctest::Approx(1.0f));

    // A radial gradient ends at the corner farthest from its centre, as an ellipse or a circle.
    const ui::style_gradient ellipse = background("radial-gradient(red, blue)");
    CHECK(ui::gradient_coordinate(ellipse, {0.0f, 0.0f}, half) == 0.0f);
    CHECK(ui::gradient_coordinate(ellipse, {100.0f, 25.0f}, half) == doctest::Approx(1.0f));
    CHECK(ui::gradient_coordinate(ellipse, {-100.0f, -25.0f}, half) == doctest::Approx(1.0f));
    const ui::style_gradient corner = background("radial-gradient(circle at left top, red, blue)");
    CHECK(ui::gradient_coordinate(corner, {-100.0f, -25.0f}, half) == doctest::Approx(0.0f));
    CHECK(ui::gradient_coordinate(corner, {100.0f, 25.0f}, half) == doctest::Approx(1.0f));
    CHECK(ui::gradient_coordinate(corner, {100.0f, -25.0f}, half) ==
          doctest::Approx(200.0f / std::sqrt(200.0f * 200.0f + 50.0f * 50.0f)));

    const math::vec4 linear = ui::gradient_vertex_parameters(right, false);
    CHECK(linear.x == 1.0f);
    CHECK(linear.y == doctest::Approx(1.0f));
    CHECK(linear.z == doctest::Approx(0.0f).epsilon(1e-5));
    const math::vec4 radial = ui::gradient_vertex_parameters(corner, true);
    CHECK(radial.x == 4.0f);
    CHECK(radial.w == 1.0f);
}

TEST_CASE("ui gradient: a panel fills and borders along its gradients' ramps")
{
    rendering_engine::gpu::backend::null::null_device device;
    ui::panel panel{device, nullptr, math::vec2{200.0f, 50.0f}};
    panel.set_background_gradient(background("linear-gradient(to right, red, blue)"));
    panel.set_border(2.0f, assets::color{255, 255, 255, 255});
    panel.set_border_gradient(style_of("border-image: radial-gradient(white, black);").border_gradient);
    const rendering_engine::ui_element_data drawn = panel.capture();
    // The fill along its ramp, then the border along its own over it.
    REQUIRE(drawn.groups.size() == 2);
    CHECK(drawn.groups[0].texture.valid());
    CHECK(drawn.groups[1].texture.valid());
    CHECK(drawn.groups[0].texture != drawn.groups[1].texture);
    REQUIRE(drawn.groups[0].vertices.size() == 4);
    CHECK(drawn.groups[0].vertices[0].gradient.x == 1.0f);
    CHECK(drawn.groups[0].vertices[0].shape.y == 0.0f);
    CHECK(drawn.groups[1].vertices[0].gradient.x == 4.0f);
    CHECK(drawn.groups[1].vertices[0].shape.y == 2.0f);
    CHECK(drawn.groups[1].vertices[0].color.a == 0);

    // Without gradients it draws one flat quad, as it always has.
    panel.set_background_gradient(std::nullopt);
    panel.set_border_gradient(std::nullopt);
    const rendering_engine::ui_element_data flat = panel.capture();
    REQUIRE(flat.groups.size() == 1);
    CHECK(flat.groups[0].vertices[0].gradient.x == 0.0f);
    CHECK(flat.groups[0].vertices[0].shape.y == 2.0f);
}
