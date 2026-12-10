// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <vector>

#include <rendering_engine/ui/layout_rect.hpp>
#include <runtime/ui_navigation.hpp>

namespace
{
    namespace ui = rendering_engine::ui;

    // A grid of 3 columns by 3 rows of 100 by 40 rects, 20 apart, in reading order.
    std::vector<ui::rect> grid()
    {
        std::vector<ui::rect> out;
        for (int row = 0; row < 3; ++row)
        {
            for (int column = 0; column < 3; ++column)
            {
                const core::math::vec2 min{static_cast<float>(column) * 120.0f, static_cast<float>(row) * 60.0f};
                out.push_back(ui::rect{min, min + core::math::vec2{100.0f, 40.0f}});
            }
        }
        return out;
    }
} // namespace

TEST_CASE("ui navigation: the focus moves to the neighbour in a grid of buttons, and stops at its edges")
{
    const std::vector<ui::rect> rects = grid();
    // From the centre.
    CHECK(runtime::navigate_rects(rects, 4, {0.0f, -1.0f}) == 1);
    CHECK(runtime::navigate_rects(rects, 4, {0.0f, 1.0f}) == 7);
    CHECK(runtime::navigate_rects(rects, 4, {-1.0f, 0.0f}) == 3);
    CHECK(runtime::navigate_rects(rects, 4, {1.0f, 0.0f}) == 5);
    // From a corner, along its row and column; nothing past the edge.
    CHECK(runtime::navigate_rects(rects, 0, {1.0f, 0.0f}) == 1);
    CHECK(runtime::navigate_rects(rects, 0, {0.0f, 1.0f}) == 3);
    CHECK_FALSE(runtime::navigate_rects(rects, 0, {-1.0f, 0.0f}).has_value());
    CHECK_FALSE(runtime::navigate_rects(rects, 8, {0.0f, 1.0f}).has_value());
    CHECK_FALSE(runtime::navigate_rects(rects, 9, {0.0f, 1.0f}).has_value());
}

TEST_CASE("ui navigation: a move keeps to its column before it jumps to another")
{
    // A wide button below a narrow one at the left, and one nearer but off to the right.
    const std::vector<ui::rect> rects{
        ui::rect{{0.0f, 0.0f}, {100.0f, 40.0f}},
        ui::rect{{0.0f, 200.0f}, {400.0f, 240.0f}},
        ui::rect{{300.0f, 60.0f}, {400.0f, 100.0f}},
    };
    CHECK(runtime::navigate_rects(rects, 0, {0.0f, 1.0f}) == 1);
    CHECK(runtime::navigate_rects(rects, 1, {0.0f, -1.0f}) == 2);
}
