// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/passes/ui_backdrop.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui_clip.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    float backdrop_of(const std::string& value)
    {
        std::string error;
        const std::optional<ui::stylesheet> parsed =
            ui::parse_stylesheet("panel { backdrop-filter: " + value + "; }", error);
        INFO(error);
        REQUIRE(parsed.has_value());
        const std::vector<std::string> classes;
        const std::vector<ui::style_node> nodes = {
            ui::style_node{"panel", "box", classes, 0, {}, ui::style_node::npos}};
        const ui::stylesheet* sheets[] = {&*parsed};
        return ui::compute_styles(nodes, sheets).front().backdrop_blur;
    }
} // namespace

TEST_CASE("ui backdrop: a backdrop filter's blur is read from a stylesheet")
{
    CHECK(backdrop_of("blur(12px)") == 12.0f);
    CHECK(backdrop_of("BLUR(3)") == 3.0f);
    CHECK(backdrop_of("none") == 0.0f);
    for (const char* bad : {"blur(-2px)", "blur()", "blur(4px", "grayscale(1)", "4px"})
    {
        CAPTURE(bad);
        std::string error;
        CHECK_FALSE(ui::parse_stylesheet(std::string{"panel { backdrop-filter: "} + bad + "; }", error).has_value());
    }
}

TEST_CASE("ui backdrop: the blur runs at half resolution, its taps out to three deviations")
{
    // A CSS blur of 10 pixels is a deviation of 5 texels at half resolution, read 15 texels either side.
    const rendering_engine::ui_backdrop_blur_plan plan = rendering_engine::plan_ui_backdrop_blur(10.0f);
    CHECK(plan.sigma == 5.0f);
    CHECK(plan.taps == 15);
    CHECK(rendering_engine::plan_ui_backdrop_blur(0.0f).sigma == 0.5f);
    CHECK(rendering_engine::plan_ui_backdrop_blur(0.0f).taps == 2);
    CHECK(rendering_engine::plan_ui_backdrop_blur(1000.0f).taps == rendering_engine::ui_backdrop_max_taps);

    // The weights fall as a Gaussian does: the centre 1, one deviation out e^-1/2.
    CHECK(rendering_engine::ui_backdrop_weight(0, 5.0f) == 1.0f);
    CHECK(rendering_engine::ui_backdrop_weight(5, 5.0f) == doctest::Approx(std::exp(-0.5f)));
    CHECK(rendering_engine::ui_backdrop_weight(15, 5.0f) < 0.012f);
}

TEST_CASE("ui backdrop: the backdrop draws inside its panel's clip and its blur covers what it reads")
{
    rendering_engine::ui_backdrop backdrop;
    backdrop.rect =
        ui::layout_rect::anchored(ui::anchor::top_left, ui::anchor::top_left, {100.0f, 50.0f}, {200.0f, 80.0f})
            .as_clip();
    backdrop.blur = 8.0f;
    const rendering_engine::ui_scissor whole = rendering_engine::full_scissor(640, 360);
    const rendering_engine::ui_scissor drawn = rendering_engine::backdrop_draw_scissor(backdrop, whole, 640, 360);
    CHECK(drawn.x == 100);
    CHECK(drawn.y == 50);
    CHECK(drawn.width == 200);
    CHECK(drawn.height == 80);

    // A clip cuts it: only the part inside both draws, and none where they do not meet.
    const rendering_engine::ui_scissor clip{150, 0, 400, 100};
    const rendering_engine::ui_scissor cut = rendering_engine::backdrop_draw_scissor(backdrop, clip, 640, 360);
    CHECK(cut.x == 150);
    CHECK(cut.width == 150);
    CHECK(cut.height == 50);
    CHECK(rendering_engine::backdrop_draw_scissor(backdrop, {400, 200, 10, 10}, 640, 360).empty());

    // The blur's region at half resolution reaches its taps past the drawn rect, held to the target.
    const rendering_engine::ui_backdrop_blur_plan plan = rendering_engine::plan_ui_backdrop_blur(8.0f);
    const rendering_engine::ui_scissor blurred =
        rendering_engine::backdrop_blur_scissor(drawn, plan, 640, 360, 320, 180);
    CHECK(blurred.x == 50 - plan.taps - 1);
    CHECK(blurred.y == 25 - plan.taps - 1);
    CHECK(blurred.x + blurred.width == 150 + plan.taps + 1);
    CHECK(blurred.y + blurred.height == 65 + plan.taps + 1);
    const rendering_engine::ui_scissor corner =
        rendering_engine::backdrop_blur_scissor({0, 0, 20, 20}, plan, 640, 360, 320, 180);
    CHECK(corner.x == 0);
    CHECK(corner.y == 0);
    CHECK(rendering_engine::backdrop_blur_scissor(rendering_engine::ui_scissor{}, plan, 640, 360, 320, 180).empty());
}

TEST_CASE("ui backdrop: a panel with a backdrop blur hands its proxy the backdrop of its rounded rect")
{
    rendering_engine::gpu::backend::null::null_device device;
    ui::panel panel{device, nullptr, math::vec2{120.0f, 60.0f}};
    panel.set_rect(
        ui::layout_rect::anchored(ui::anchor::top_left, ui::anchor::top_left, {10.0f, 20.0f}, {120.0f, 60.0f}));
    panel.set_corner_radius(12.0f);
    CHECK_FALSE(panel.capture().backdrop.has_value());

    const std::uint64_t before = panel.revision();
    panel.set_backdrop_blur(6.0f);
    CHECK(panel.revision() != before);
    const rendering_engine::ui_element_data drawn = panel.capture();
    REQUIRE(drawn.backdrop.has_value());
    CHECK(drawn.backdrop->blur == 6.0f);
    CHECK(drawn.backdrop->radius == 12.0f);
    CHECK(drawn.backdrop->rect.resolved_min({640.0f, 360.0f}).x == 10.0f);
    CHECK(drawn.backdrop->rect.resolved_max({640.0f, 360.0f}).y == 80.0f);
    // Its fill still draws, over the backdrop.
    CHECK_FALSE(drawn.groups.empty());

    panel.set_backdrop_blur(0.0f);
    CHECK_FALSE(panel.capture().backdrop.has_value());
}
