// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <initializer_list>

#include <core/math/constants.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/sprite_batch.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    // A 640 x 360 drawable, the parent of every top-level element.
    const ui::rect drawable = ui::drawable_rect(math::vec2{640.0f, 360.0f});

    // Where the ui vertex shader puts a vertex of an unrotated quad on a
    // drawable @p size pixels large, before it snaps the pivot.
    math::vec2 vertex_position(const rendering_engine::ui_vertex& vertex, const math::vec2& size)
    {
        return vertex.pivot_anchor * size + vertex.pivot_offset + vertex.corner_anchor * size + vertex.corner_offset;
    }
} // namespace

TEST_CASE("ui layout: an anchored rect sits its pivot the offset away from the anchor")
{
    const ui::layout_rect layout = ui::layout_rect::anchored(
        ui::anchor::bottom_right, ui::anchor::bottom_right, math::vec2{-12.0f, -12.0f}, math::vec2{56.0f, 32.0f});

    CHECK(layout.resolved_size(drawable) == math::vec2{56.0f, 32.0f});
    CHECK(layout.resolved_pivot(drawable) == math::vec2{628.0f, 348.0f});
    const ui::rect resolved = layout.resolve(drawable);
    CHECK(resolved.min == math::vec2{572.0f, 316.0f});
    CHECK(resolved.max == math::vec2{628.0f, 348.0f});
}

TEST_CASE("ui layout: a centred pivot centres the rect on its position")
{
    const ui::layout_rect layout = ui::layout_rect::anchored(
        ui::anchor::center, ui::anchor::center, math::vec2{10.0f, 0.0f}, math::vec2{100.0f, 40.0f});

    const ui::rect resolved = layout.resolve(drawable);
    CHECK(resolved.min == math::vec2{280.0f, 160.0f});
    CHECK(resolved.max == math::vec2{380.0f, 200.0f});
}

TEST_CASE("ui layout: a stretched rect follows its parent, inset at each edge")
{
    const ui::layout_rect layout = ui::layout_rect::stretched(
        ui::anchor::top_left, ui::anchor::bottom_right, math::vec2{10.0f, 20.0f}, math::vec2{30.0f, 40.0f});

    const ui::rect resolved = layout.resolve(drawable);
    CHECK(resolved.min == math::vec2{10.0f, 20.0f});
    CHECK(resolved.max == math::vec2{610.0f, 320.0f});

    // Twice the parent: the insets stay the same number of pixels.
    const ui::rect larger = layout.resolve(ui::drawable_rect(math::vec2{1280.0f, 720.0f}));
    CHECK(larger.min == math::vec2{10.0f, 20.0f});
    CHECK(larger.max == math::vec2{1250.0f, 680.0f});
}

TEST_CASE("ui layout: a rect resolves inside a parent that does not start at the origin")
{
    ui::rect parent{};
    parent.min = math::vec2{100.0f, 50.0f};
    parent.max = math::vec2{300.0f, 150.0f};
    const ui::layout_rect layout = ui::layout_rect::anchored(
        ui::anchor::top_right, ui::anchor::top_right, math::vec2{-5.0f, 5.0f}, math::vec2{20.0f, 10.0f});

    const ui::rect resolved = layout.resolve(parent);
    CHECK(resolved.min == math::vec2{275.0f, 55.0f});
    CHECK(resolved.max == math::vec2{295.0f, 65.0f});
}

TEST_CASE("ui layout: hit tests include the min edges and exclude the max edges")
{
    const ui::layout_rect layout = ui::layout_rect::anchored(
        ui::anchor::top_left, ui::anchor::top_left, math::vec2{10.0f, 10.0f}, math::vec2{20.0f, 20.0f});

    CHECK(layout.contains(drawable, math::vec2{10.0f, 10.0f}));
    CHECK(layout.contains(drawable, math::vec2{29.5f, 29.5f}));
    CHECK_FALSE(layout.contains(drawable, math::vec2{30.0f, 20.0f}));
    CHECK_FALSE(layout.contains(drawable, math::vec2{20.0f, 30.0f}));
    CHECK_FALSE(layout.contains(drawable, math::vec2{9.5f, 20.0f}));
}

TEST_CASE("ui layout: a hit test turns with the rect about its pivot")
{
    // 40 x 10 around a centred pivot at (100, 100), turned a quarter
    // clockwise: it now spans 10 across and 40 down.
    ui::layout_rect layout = ui::layout_rect::anchored(
        ui::anchor::top_left, ui::anchor::center, math::vec2{100.0f, 100.0f}, math::vec2{40.0f, 10.0f});
    layout.rotation = math::pi * 0.5f;

    CHECK(layout.contains(drawable, math::vec2{100.0f, 115.0f}));
    CHECK(layout.contains(drawable, math::vec2{100.0f, 85.0f}));
    CHECK_FALSE(layout.contains(drawable, math::vec2{115.0f, 100.0f}));
    CHECK_FALSE(layout.contains(drawable, math::vec2{85.0f, 100.0f}));
}

TEST_CASE("ui layout: window coordinates scale to drawable pixels")
{
    const math::vec2 window{800.0f, 450.0f};
    const math::vec2 pixels{1600.0f, 900.0f};
    CHECK(ui::window_to_pixels(math::vec2{400.0f, 225.0f}, window, pixels) == math::vec2{800.0f, 450.0f});
    // A degenerate window maps nothing.
    CHECK(ui::window_to_pixels(math::vec2{3.0f, 4.0f}, math::vec2{0.0f, 450.0f}, pixels) == math::vec2{3.0f, 4.0f});
}

TEST_CASE("ui layout: layout rects compare field by field")
{
    const ui::layout_rect a = ui::layout_rect::anchored(
        ui::anchor::center, ui::anchor::center, math::vec2{0.0f, 0.0f}, math::vec2{10.0f, 10.0f});
    ui::layout_rect b = a;
    CHECK(a == b);
    b.rotation = 0.5f;
    CHECK(a != b);
}

TEST_CASE("ui sprite batch: a layout rect's quad lands on the rect it resolves to at any drawable size")
{
    const ui::layout_rect layout = ui::layout_rect::stretched(
        math::vec2{0.25f, 0.0f}, math::vec2{0.75f, 1.0f}, math::vec2{4.0f, 8.0f}, math::vec2{2.0f, 6.0f});

    ui::sprite_batch batch{nullptr};
    batch.add(rendering_engine::gpu::texture{}, layout, assets::color{10, 20, 30, 40});
    const rendering_engine::ui_element_data data = batch.capture();
    REQUIRE(data.groups.size() == 1);
    REQUIRE(data.groups.front().vertices.size() == 4);

    for (const math::vec2 size : {math::vec2{640.0f, 360.0f}, math::vec2{1920.0f, 1080.0f}})
    {
        const ui::rect expected = layout.resolve(ui::drawable_rect(size));
        const auto& vertices = data.groups.front().vertices;
        // Top-left, top-right, bottom-right, bottom-left.
        CHECK(vertex_position(vertices[0], size) == expected.min);
        CHECK(vertex_position(vertices[1], size) == math::vec2{expected.max.x, expected.min.y});
        CHECK(vertex_position(vertices[2], size) == expected.max);
        CHECK(vertex_position(vertices[3], size) == math::vec2{expected.min.x, expected.max.y});
    }
    CHECK(data.groups.front().vertices[0].color.a == 40);
}

TEST_CASE("ui sprite batch: quads group by texture in first-use order and empty groups drop out")
{
    rendering_engine::gpu::texture first{};
    first.id = 7;
    rendering_engine::gpu::texture second{};
    second.id = 3;

    ui::sprite_batch batch{nullptr};
    const ui::sprite_quad quad{};
    batch.add(first, quad);
    batch.add(second, quad);
    batch.add(first, quad);
    CHECK(batch.quad_count() == 3);

    rendering_engine::ui_element_data data = batch.capture();
    REQUIRE(data.groups.size() == 2);
    CHECK(data.groups[0].texture == first);
    CHECK(data.groups[0].vertices.size() == 8);
    CHECK(data.groups[1].texture == second);

    const uint64_t revision = batch.revision();
    batch.clear();
    batch.add(second, quad);
    CHECK(batch.revision() > revision);
    data = batch.capture();
    REQUIRE(data.groups.size() == 1);
    CHECK(data.groups[0].texture == second);
}
