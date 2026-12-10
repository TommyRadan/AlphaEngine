// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/shadow.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    // The styles of a panel and of a label inside it, the label's own rule given apart.
    std::vector<ui::computed_style> styles_of(const std::string& panel_rule, const std::string& label_rule = "")
    {
        std::string error;
        const std::optional<ui::stylesheet> parsed =
            ui::parse_stylesheet("panel { " + panel_rule + " } label { " + label_rule + " }", error);
        INFO(error);
        REQUIRE(parsed.has_value());
        const std::vector<std::string> classes;
        const std::vector<ui::style_node> nodes = {ui::style_node{"panel", "box", classes, 0, {}, ui::style_node::npos},
                                                   ui::style_node{"label", "text", classes, 0, {}, 0}};
        const ui::stylesheet* sheets[] = {&*parsed};
        return ui::compute_styles(nodes, sheets);
    }

    // Whether @p point lies in the rounded rect of @p half_size and @p radius about the origin.
    bool inside(math::vec2 point, math::vec2 half_size, float radius)
    {
        radius = std::min(radius, std::min(half_size.x, half_size.y));
        const float qx = std::abs(point.x) - half_size.x + radius;
        const float qy = std::abs(point.y) - half_size.y + radius;
        const float outside =
            std::sqrt(std::max(qx, 0.0f) * std::max(qx, 0.0f) + std::max(qy, 0.0f) * std::max(qy, 0.0f));
        return outside + std::min(std::max(qx, qy), 0.0f) - radius <= 0.0f;
    }

    // The blurred box's coverage at @p point by brute force: the box sampled on a fine grid, weighted by the Gaussian.
    float sampled_shadow(math::vec2 point, math::vec2 half_size, float radius, float sigma)
    {
        constexpr float pi = 3.14159265358979f;
        const float step = sigma / 24.0f;
        const int reach = 96;
        double sum = 0.0;
        for (int y = -reach; y <= reach; ++y)
        {
            for (int x = -reach; x <= reach; ++x)
            {
                const math::vec2 offset{(static_cast<float>(x) + 0.5f) * step, (static_cast<float>(y) + 0.5f) * step};
                if (inside(point - offset, half_size, radius))
                {
                    sum += std::exp(-(offset.x * offset.x + offset.y * offset.y) / (2.0f * sigma * sigma));
                }
            }
        }
        return static_cast<float>(sum * step * step / (2.0 * pi * sigma * sigma));
    }
} // namespace

TEST_CASE("ui shadow: box and text shadows and the outline are read from a stylesheet")
{
    const std::vector<ui::computed_style> styles =
        styles_of("box-shadow: 0 4px 12px rgba(0, 0, 0, 0.5), inset 2 3 4 -1 #ff0000;",
                  "text-shadow: #00000080 1px 2px 3px; text-outline: 2px white;");
    const ui::computed_style& panel = styles[0];
    REQUIRE(panel.box_shadows.size() == 2);
    CHECK(panel.box_shadows[0].offset_x == 0.0f);
    CHECK(panel.box_shadows[0].offset_y == 4.0f);
    CHECK(panel.box_shadows[0].blur == 12.0f);
    CHECK(panel.box_shadows[0].spread == 0.0f);
    CHECK(panel.box_shadows[0].color.a == 128);
    CHECK_FALSE(panel.box_shadows[0].inset);
    CHECK(panel.box_shadows[1].inset);
    CHECK(panel.box_shadows[1].spread == -1.0f);
    CHECK(panel.box_shadows[1].color.r == 255);
    CHECK(panel.box_shadows[1].color.g == 0);

    // The text's shadow and outline, with a colour before the lengths; a colour left out is black.
    const ui::computed_style& label = styles[1];
    REQUIRE(label.text_shadows.size() == 1);
    CHECK(label.text_shadows[0].offset_x == 1.0f);
    CHECK(label.text_shadows[0].offset_y == 2.0f);
    CHECK(label.text_shadows[0].blur == 3.0f);
    CHECK(label.text_shadows[0].color.a == 128);
    CHECK(label.text_outline_width == 2.0f);
    CHECK(label.text_outline_color.g == 255);
    CHECK(label.box_shadows.empty());
    CHECK(styles_of("box-shadow: 1px 1px;")[0].box_shadows[0].color.a == 255);

    // The text's are inherited, the box's are not; none clears them.
    const std::vector<ui::computed_style> inherited =
        styles_of("text-shadow: 1px 1px red; text-outline: 1px blue; box-shadow: 1px 1px red;");
    CHECK(inherited[1].text_shadows.size() == 1);
    CHECK(inherited[1].text_outline_width == 1.0f);
    CHECK(inherited[1].box_shadows.empty());
    const std::vector<ui::computed_style> cleared =
        styles_of("text-shadow: 1px 1px red; text-outline: 1px blue;", "text-shadow: none; text-outline: none;");
    CHECK(cleared[1].text_shadows.empty());
    CHECK(cleared[1].text_outline_width == 0.0f);

    for (const char* bad : {"box-shadow: 1px;",
                            "box-shadow: 1px 2px 3px 4px 5px;",
                            "box-shadow: 1px 2px -3px;",
                            "box-shadow: 1px 2px red blue;",
                            "text-shadow: inset 1px 2px;",
                            "text-shadow: 1px 2px 3px 4px;",
                            "text-outline: -1px red;",
                            "text-outline: 1px bleu;"})
    {
        CAPTURE(bad);
        std::string error;
        CHECK_FALSE(ui::parse_stylesheet(std::string{"panel { "} + bad + " }", error).has_value());
    }
}

TEST_CASE("ui shadow: the analytic blur matches the box blurred by brute force")
{
    struct shape
    {
        math::vec2 half_size;
        float radius;
        float sigma;
    };
    for (const shape& box : {shape{math::vec2{60.0f, 30.0f}, 0.0f, 4.0f},
                             shape{math::vec2{60.0f, 30.0f}, 12.0f, 6.0f},
                             shape{math::vec2{20.0f, 20.0f}, 20.0f, 3.0f},
                             shape{math::vec2{40.0f, 8.0f}, 6.0f, 5.0f}})
    {
        CAPTURE(box.half_size.x);
        CAPTURE(box.half_size.y);
        CAPTURE(box.radius);
        CAPTURE(box.sigma);
        float worst = 0.0f;
        const float reach = 3.0f * box.sigma;
        for (int y = -8; y <= 8; ++y)
        {
            for (int x = -8; x <= 8; ++x)
            {
                const math::vec2 point{static_cast<float>(x) / 8.0f * (box.half_size.x + reach),
                                       static_cast<float>(y) / 8.0f * (box.half_size.y + reach)};
                const float analytic = ui::rounded_box_shadow(point, box.half_size, box.radius, box.sigma);
                const float sampled = sampled_shadow(point, box.half_size, box.radius, box.sigma);
                worst = std::max(worst, std::abs(analytic - sampled));
            }
        }
        CHECK(worst < 0.02f);
    }

    // Deep inside it is covered, far outside it is not, and on a straight edge it is half covered.
    const math::vec2 half{50.0f, 50.0f};
    CHECK(ui::rounded_box_shadow(math::vec2{0.0f, 0.0f}, half, 10.0f, 4.0f) == doctest::Approx(1.0f).epsilon(0.002));
    CHECK(ui::rounded_box_shadow(math::vec2{80.0f, 0.0f}, half, 10.0f, 4.0f) == doctest::Approx(0.0f).epsilon(0.002));
    CHECK(ui::rounded_box_shadow(math::vec2{50.0f, 0.0f}, half, 10.0f, 4.0f) == doctest::Approx(0.5f).epsilon(0.002));
}

TEST_CASE("ui shadow: a shadow's box is moved by its offset and grown by its spread, an inset one's shrunk")
{
    ui::style_shadow shadow;
    shadow.offset_x = 3.0f;
    shadow.offset_y = -2.0f;
    shadow.spread = 4.0f;
    shadow.blur = 10.0f;
    const ui::shadow_rect grown = ui::shadow_box(shadow, math::vec2{20.0f, 10.0f}, 5.0f);
    CHECK(grown.center.x == 3.0f);
    CHECK(grown.center.y == -2.0f);
    CHECK(grown.half_size.x == 24.0f);
    CHECK(grown.half_size.y == 14.0f);
    CHECK(grown.radius == 9.0f);
    CHECK(ui::shadow_box(shadow, math::vec2{20.0f, 10.0f}, 0.0f).radius == 0.0f);
    CHECK(ui::shadow_sigma(10.0f) == 5.0f);
    CHECK(ui::shadow_sigma(0.0f) == ui::min_shadow_sigma);
    CHECK(ui::shadow_reach(shadow) == 3.0f + 4.0f + 15.0f);

    shadow.inset = true;
    const ui::shadow_rect hole = ui::shadow_box(shadow, math::vec2{20.0f, 10.0f}, 5.0f);
    CHECK(hole.half_size.x == 16.0f);
    CHECK(hole.half_size.y == 6.0f);
    CHECK(hole.radius == 1.0f);
    CHECK(ui::shadow_vertex_parameters(shadow).x == ui::shadow_mode_inset);
    CHECK(ui::shadow_vertex_parameters(shadow).y == 5.0f);
    CHECK(ui::shadow_vertex_parameters(shadow).z == 3.0f);
    CHECK(ui::shadow_vertex_parameters(shadow).w == -2.0f);

    // A text effect: a texel of a field spread over 4 texels spans 128 / 255 / 4 of its range.
    const math::vec4 text = ui::text_effect_parameters(4.0f, 2.0f, 3.0f);
    CHECK(text.x == ui::text_effect_mode);
    CHECK(text.y == doctest::Approx(128.0f / 255.0f / 4.0f));
    CHECK(text.z == 2.0f);
    CHECK(text.w == 3.0f);
}

TEST_CASE("ui shadow: a panel draws its outer shadows under it and its inset ones inside its border")
{
    rendering_engine::gpu::backend::null::null_device device;
    ui::panel panel{device, nullptr, math::vec2{200.0f, 50.0f}};
    panel.set_border(2.0f, assets::color{255, 255, 255, 255});
    panel.set_corner_radius(6.0f);
    const rendering_engine::ui_element_data plain = panel.capture();
    REQUIRE(plain.groups.size() == 1);
    REQUIRE(plain.groups[0].vertices.size() == 4);

    ui::style_shadow outer;
    outer.offset_y = 4.0f;
    outer.blur = 8.0f;
    outer.color = assets::color{0, 0, 0, 128};
    ui::style_shadow inset = outer;
    inset.inset = true;
    inset.spread = 1.0f;
    ui::style_shadow hidden = outer;
    hidden.color.a = 0;
    panel.set_box_shadows({outer, inset, hidden});
    const rendering_engine::ui_element_data drawn = panel.capture();
    // The outer shadow and the fill in one group, in that order, then the inset shadow over the fill.
    REQUIRE(drawn.groups.size() == 2);
    REQUIRE(drawn.groups[0].vertices.size() == 8);
    const rendering_engine::ui_vertex& shadow = drawn.groups[0].vertices[0];
    CHECK(shadow.gradient.x == ui::shadow_mode_outer);
    CHECK(shadow.gradient.y == 4.0f);
    CHECK(shadow.gradient.w == 4.0f);
    CHECK(shadow.color.a == 128);
    const float reach = ui::shadow_reach(outer);
    CHECK(shadow.corner_offset.x == plain.groups[0].vertices[0].corner_offset.x - reach);
    CHECK(shadow.shape_min_offset.x == plain.groups[0].vertices[0].shape_min_offset.x);
    CHECK(drawn.groups[0].vertices[4].gradient.x == 0.0f);
    CHECK(drawn.groups[0].vertices[4].shape.y == 2.0f);
    REQUIRE(drawn.groups[1].vertices.size() == 4);
    const rendering_engine::ui_vertex& inner = drawn.groups[1].vertices[0];
    CHECK(inner.gradient.x == ui::shadow_mode_inset);
    CHECK(inner.shape.x == 4.0f);
    CHECK(inner.shape.y == 1.0f);
    CHECK(inner.shape_min_offset.x == plain.groups[0].vertices[0].shape_min_offset.x + 2.0f);
    CHECK(inner.corner_offset.x == plain.groups[0].vertices[0].corner_offset.x);

    panel.set_box_shadows({});
    CHECK(panel.capture().groups.size() == 1);
}
