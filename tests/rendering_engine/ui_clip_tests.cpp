// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <initializer_list>

#include <assets/color.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/sprite_batch.hpp>
#include <rendering_engine/ui_clip.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;
    using rendering_engine::resolve_scissor;
    using rendering_engine::ui_clip;
    using rendering_engine::ui_scissor;

    // A clip fixed in pixels, from @p min to @p max (top-left origin).
    ui_clip pixel_clip(const math::vec2& min, const math::vec2& max)
    {
        ui_clip clip{};
        clip.offset_min = min;
        clip.offset_max = max;
        return clip;
    }

    ui_scissor scissor(int32_t x, int32_t y, int32_t width, int32_t height)
    {
        return ui_scissor{x, y, width, height};
    }
} // namespace

TEST_CASE("ui clip: a whole-pixel clip becomes a scissor measured from the top-left corner")
{
    // Rows 10 .. 29 from the top of a 100-row target, counted from the
    // top as both UI space and the scissor are.
    const ui_scissor result = resolve_scissor(pixel_clip({20.0f, 10.0f}, {60.0f, 30.0f}), 200, 100);
    CHECK(result == scissor(20, 10, 40, 20));
    CHECK_FALSE(result.empty());
}

TEST_CASE("ui clip: a fractional edge keeps the pixels whose centres lie inside")
{
    // Column 10's centre (10.5) is inside a clip starting at 10.4, column
    // 20's (20.5) is not inside one ending at 20.5, and column 20 is
    // inside one ending at 20.6.
    CHECK(resolve_scissor(pixel_clip({10.4f, 0.0f}, {20.5f, 10.0f}), 100, 10) == scissor(10, 0, 10, 10));
    CHECK(resolve_scissor(pixel_clip({10.6f, 0.0f}, {20.6f, 10.0f}), 100, 10) == scissor(11, 0, 10, 10));
}

TEST_CASE("ui clip: a clip is clamped to the target")
{
    CHECK(resolve_scissor(pixel_clip({-50.0f, -5.0f}, {50.0f, 300.0f}), 200, 100) == scissor(0, 0, 50, 100));
    CHECK(resolve_scissor(pixel_clip({150.0f, 90.0f}, {400.0f, 400.0f}), 200, 100) == scissor(150, 90, 50, 10));
}

TEST_CASE("ui clip: a clip off the target, inverted or thinner than a pixel centre is empty")
{
    CHECK(resolve_scissor(pixel_clip({300.0f, 10.0f}, {400.0f, 20.0f}), 200, 100).empty());
    CHECK(resolve_scissor(pixel_clip({60.0f, 10.0f}, {20.0f, 30.0f}), 200, 100).empty());
    CHECK(resolve_scissor(pixel_clip({10.6f, 10.0f}, {11.4f, 30.0f}), 200, 100).empty());
    CHECK(resolve_scissor(pixel_clip({0.0f, 0.0f}, {10.0f, 10.0f}), 0, 0).empty());
}

TEST_CASE("ui clip: an anchored clip follows the drawable's size")
{
    // 100 x 50 pixels pinned 10 pixels in from the bottom-right corner.
    ui_clip clip{};
    clip.anchor_min = ui::anchor::bottom_right;
    clip.anchor_max = ui::anchor::bottom_right;
    clip.offset_min = math::vec2{-110.0f, -60.0f};
    clip.offset_max = math::vec2{-10.0f, -10.0f};

    CHECK(resolve_scissor(clip, 640, 360) == scissor(530, 300, 100, 50));
    CHECK(resolve_scissor(clip, 1280, 720) == scissor(1170, 660, 100, 50));
}

TEST_CASE("ui clip: the full scissor covers the target")
{
    CHECK(rendering_engine::full_scissor(640, 360) == scissor(0, 0, 640, 360));
}

TEST_CASE("ui clip: a layout rect's clip covers the rect it resolves to at any drawable size")
{
    ui::layout_rect anchored = ui::layout_rect::anchored(
        ui::anchor::center, math::vec2{0.25f, 0.75f}, math::vec2{8.0f, -4.0f}, math::vec2{120.0f, 80.0f});
    anchored.rotation = 0.3f;
    const ui::layout_rect stretched = ui::layout_rect::stretched(
        math::vec2{0.0f, 0.5f}, math::vec2{1.0f, 1.0f}, math::vec2{16.0f, 4.0f}, math::vec2{8.0f, 12.0f});

    for (const ui::layout_rect& layout : {anchored, stretched})
    {
        const ui_clip clip = layout.as_clip();
        for (const math::vec2 size : {math::vec2{640.0f, 360.0f}, math::vec2{1920.0f, 1080.0f}})
        {
            const ui::rect expected = layout.resolve(ui::drawable_rect(size));
            CHECK(clip.resolved_min(size) == expected.min);
            CHECK(clip.resolved_max(size) == expected.max);
        }
    }
}

TEST_CASE("ui clip: an element's clip reaches what it captures and moves its revision")
{
    ui::sprite_batch batch{nullptr};
    batch.add(rendering_engine::gpu::texture{}, ui::sprite_quad{});
    CHECK_FALSE(batch.capture().clip.has_value());

    const ui::layout_rect viewport = ui::layout_rect::anchored(
        ui::anchor::top_left, ui::anchor::top_left, math::vec2{10.0f, 20.0f}, math::vec2{100.0f, 50.0f});
    uint64_t revision = batch.revision();
    batch.set_clip(viewport);
    CHECK(batch.revision() > revision);
    const rendering_engine::ui_element_data clipped = batch.capture();
    REQUIRE(clipped.clip.has_value());
    CHECK(*clipped.clip == viewport.as_clip());
    REQUIRE(clipped.groups.size() == 1);

    // Setting the same clip again changes nothing.
    revision = batch.revision();
    batch.set_clip(viewport);
    CHECK(batch.revision() == revision);

    batch.clear_clip();
    CHECK(batch.revision() > revision);
    CHECK_FALSE(batch.capture().clip.has_value());
    CHECK_FALSE(batch.get_clip().has_value());
}

TEST_CASE("ui clip: an element takes hits only inside its clip")
{
    const ui::rect drawable = ui::drawable_rect(math::vec2{640.0f, 360.0f});
    ui::sprite_batch batch{nullptr};
    CHECK(batch.clip_contains(drawable, math::vec2{500.0f, 300.0f}));

    ui::layout_rect viewport = ui::layout_rect::anchored(
        ui::anchor::top_left, ui::anchor::top_left, math::vec2{10.0f, 20.0f}, math::vec2{100.0f, 50.0f});
    // The clip is an axis-aligned scissor: its rotation does not turn the hit test.
    viewport.rotation = 1.0f;
    batch.set_clip(viewport);
    CHECK(batch.clip_contains(drawable, math::vec2{10.0f, 20.0f}));
    CHECK(batch.clip_contains(drawable, math::vec2{109.5f, 69.5f}));
    CHECK_FALSE(batch.clip_contains(drawable, math::vec2{110.0f, 40.0f}));
    CHECK_FALSE(batch.clip_contains(drawable, math::vec2{50.0f, 70.0f}));
}

TEST_CASE("ui element: its opacity scales every quad's alpha, keeps a text icon's mark and draws nothing at 0")
{
    ui::sprite_batch batch{nullptr};
    ui::sprite_quad quad{};
    quad.color = assets::color{255, 255, 255, 200};
    quad.border_color = assets::color{0, 0, 0, 1};
    batch.add(rendering_engine::gpu::texture{}, quad);
    CHECK(batch.opacity() == 1.0f);

    uint64_t revision = batch.revision();
    batch.set_opacity(0.5f);
    CHECK(batch.revision() > revision);
    const rendering_engine::ui_element_data half = batch.capture();
    REQUIRE(half.groups.size() == 1);
    REQUIRE_FALSE(half.groups[0].vertices.empty());
    for (const rendering_engine::ui_vertex& vertex : half.groups[0].vertices)
    {
        CHECK(vertex.color.a == 100);
        CHECK(vertex.border_color.a == 1);
    }

    // The same opacity again changes nothing; out of range is clamped.
    revision = batch.revision();
    batch.set_opacity(0.5f);
    CHECK(batch.revision() == revision);
    batch.set_opacity(2.0f);
    CHECK(batch.opacity() == 1.0f);
    CHECK(batch.capture().groups[0].vertices[0].color.a == 200);

    batch.set_opacity(0.0f);
    CHECK(batch.capture().groups.empty());
}
