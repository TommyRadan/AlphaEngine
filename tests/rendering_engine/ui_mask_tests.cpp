// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/mask.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    bool near(const math::vec2& a, const math::vec2& b)
    {
        return std::abs(a.x - b.x) < 1e-3f && std::abs(a.y - b.y) < 1e-3f;
    }

    // A rect of the drawable from @p min, @p size pixels large.
    ui::layout_rect pixels(math::vec2 min, math::vec2 size)
    {
        return ui::layout_rect::anchored(ui::anchor::top_left, ui::anchor::top_left, min, size);
    }

    const ui::rect drawable = ui::drawable_rect({640.0f, 360.0f});
} // namespace

TEST_CASE("ui mask: a rounded mask covers its rect but the corners its radius cuts")
{
    const math::vec2 low{100.0f, 100.0f};
    const math::vec2 high{200.0f, 160.0f};
    CHECK(ui::rounded_mask_coverage({150.0f, 130.0f}, low, high, 20.0f) == 1.0f);
    CHECK(ui::rounded_mask_coverage({300.0f, 130.0f}, low, high, 20.0f) == 0.0f);
    // On a straight edge a pixel centred on it is half covered.
    CHECK(ui::rounded_mask_coverage({100.0f, 130.0f}, low, high, 20.0f) == doctest::Approx(0.5f));
    // The corner's own pixel lies outside the arc; one well inside the arc is kept.
    CHECK(ui::rounded_mask_coverage({102.0f, 102.0f}, low, high, 20.0f) == 0.0f);
    CHECK(ui::rounded_mask_coverage({110.0f, 110.0f}, low, high, 20.0f) == 1.0f);
    // A radius larger than the rect is held to half its short side: a capsule.
    CHECK(ui::rounded_mask_coverage({105.0f, 105.0f}, low, high, 500.0f) == 0.0f);
    CHECK(ui::rounded_mask_coverage({150.0f, 105.0f}, low, high, 500.0f) == 1.0f);
}

TEST_CASE("ui mask: hit testing goes through a rounded mask and an image mask")
{
    ui::element_mask round;
    round.rect = pixels({100.0f, 100.0f}, {80.0f, 80.0f});
    round.radius = 40.0f;
    // A circle: its centre and the middle of each side take hits, its corners do not.
    CHECK(ui::mask_contains(round, drawable, {140.0f, 140.0f}));
    CHECK(ui::mask_contains(round, drawable, {101.0f, 140.0f}));
    CHECK(ui::mask_contains(round, drawable, {140.0f, 178.0f}));
    CHECK_FALSE(ui::mask_contains(round, drawable, {104.0f, 104.0f}));
    CHECK_FALSE(ui::mask_contains(round, drawable, {176.0f, 176.0f}));
    CHECK_FALSE(ui::mask_contains(round, drawable, {90.0f, 140.0f}));

    // An image whose right half is clear: the left half of the rect takes hits, the right half none.
    auto alpha = std::make_shared<ui::mask_alpha>();
    alpha->width = 4;
    alpha->height = 2;
    alpha->alpha = {255, 255, 0, 0, 255, 200, 64, 0};
    CHECK(alpha->at({0.1f, 0.2f}) == 1.0f);
    CHECK(alpha->at({0.9f, 0.9f}) == 0.0f);
    CHECK(alpha->at({1.5f, 0.5f}) == 0.0f);
    ui::element_mask image;
    image.rect = pixels({0.0f, 0.0f}, {200.0f, 100.0f});
    image.alpha = alpha;
    CHECK(ui::mask_contains(image, drawable, {20.0f, 20.0f}));
    CHECK(ui::mask_contains(image, drawable, {70.0f, 80.0f}));
    CHECK_FALSE(ui::mask_contains(image, drawable, {120.0f, 20.0f}));
    CHECK_FALSE(ui::mask_contains(image, drawable, {120.0f, 80.0f}));
    CHECK_FALSE(ui::mask_contains(image, drawable, {250.0f, 20.0f}));
}

TEST_CASE("ui mask: an element hands its mask to its proxy and takes hits only inside it")
{
    rendering_engine::gpu::backend::null::null_device device;
    ui::panel panel{device, nullptr, math::vec2{80.0f, 80.0f}};
    panel.set_rect(pixels({100.0f, 100.0f}, {80.0f, 80.0f}));
    CHECK_FALSE(panel.capture().mask.has_value());
    CHECK(panel.contains(drawable, {101.0f, 101.0f}));

    ui::element_mask mask;
    mask.rect = pixels({100.0f, 100.0f}, {80.0f, 80.0f});
    mask.radius = 40.0f;
    const std::uint64_t before = panel.revision();
    panel.set_mask(mask);
    CHECK(panel.revision() != before);
    const rendering_engine::ui_element_data drawn = panel.capture();
    REQUIRE(drawn.mask.has_value());
    CHECK(drawn.mask->radius == 40.0f);
    CHECK_FALSE(drawn.mask->image.valid());
    CHECK(near(drawn.mask->rect.resolved_min({640.0f, 360.0f}), {100.0f, 100.0f}));
    CHECK(near(drawn.mask->rect.resolved_max({640.0f, 360.0f}), {180.0f, 180.0f}));
    CHECK_FALSE(panel.contains(drawable, {101.0f, 101.0f}));
    CHECK(panel.contains(drawable, {140.0f, 140.0f}));

    // The same mask again changes nothing; clearing it takes the corners back.
    const std::uint64_t masked = panel.revision();
    panel.set_mask(mask);
    CHECK(panel.revision() == masked);
    panel.clear_mask();
    CHECK_FALSE(panel.capture().mask.has_value());
    CHECK(panel.contains(drawable, {101.0f, 101.0f}));
}

TEST_CASE("ui mask: a widget styled to mask cuts itself and its subtree, scaled with the document")
{
    std::string error;
    const std::optional<ui::stylesheet> sheet = ui::parse_stylesheet(
        "panel { mask: shape; border-radius: 12px; } #picture { mask-image: url(ui/round.png); }", error);
    INFO(error);
    REQUIRE(sheet.has_value());
    CHECK_FALSE(ui::parse_stylesheet("panel { mask: circle; }", error).has_value());
    CHECK_FALSE(ui::parse_stylesheet("panel { mask-image: round.png; }", error).has_value());

    const std::optional<ui::document> doc = ui::parse_document(R"({
        "format": "alphaengine.ui", "version": 1,
        "widgets": [
            { "name": "frame", "type": "panel", "anchor": "top_left", "size": [100, 60],
              "children": [ { "name": "inner", "type": "group", "anchor": "top_left", "size": [20, 20] } ] },
            { "name": "picture", "type": "group", "anchor": "top_left", "position": [200, 0], "size": [50, 50],
              "children": [ { "name": "fill", "type": "group", "anchor": "top_left", "size": [10, 10] } ] },
            { "name": "plain", "type": "group", "anchor": "top_left", "size": [10, 10] }
        ] })",
                                                               error);
    INFO(error);
    REQUIRE(doc.has_value());
    const ui::stylesheet* sheets[] = {&*sheet};
    ui::document_style_sources sources;
    sources.theme = sheets[0];
    const std::vector<ui::computed_style> styles = ui::style_document(*doc, sources);
    const std::vector<ui::placed_widget> placed = ui::place_document(*doc, styles);
    REQUIRE(placed.size() == 5);

    REQUIRE(placed[0].mask.has_value());
    CHECK(placed[0].mask->radius == 12.0f);
    CHECK(placed[0].mask->image.empty());
    CHECK(near(placed[0].mask->rect.resolve(drawable).max, {100.0f, 60.0f}));
    REQUIRE(placed[1].mask.has_value());
    CHECK(*placed[1].mask == *placed[0].mask);

    REQUIRE(placed[2].mask.has_value());
    CHECK(placed[2].mask->image == "ui/round.png");
    CHECK(placed[2].mask->radius == 0.0f);
    CHECK(near(placed[2].mask->rect.resolve(drawable).min, {200.0f, 0.0f}));
    REQUIRE(placed[3].mask.has_value());
    CHECK(placed[3].mask->image == "ui/round.png");
    CHECK_FALSE(placed[4].mask.has_value());
}
