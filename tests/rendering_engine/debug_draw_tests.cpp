// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/constants.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <rendering_engine/debug_draw/draw_list.hpp>
#include <rendering_engine/render_world.hpp>

// The debug-draw list and the shapes the immediate-mode functions record into it run without a GPU: the list is a
// plain container a default-constructed render_world owns, and the shapes are built through the detail functions,
// which every build compiles (the public wrappers record only in tools builds).

namespace
{
    namespace math = core::math;
    namespace dd = rendering_engine::debug_draw;

    constexpr float k_epsilon = 1e-4f;

    const math::vec3 k_white{1.0f, 1.0f, 1.0f};
    const math::vec3 k_grey{0.5f, 0.5f, 0.5f};

    bool near(const math::vec3& a, const math::vec3& b)
    {
        return math::distance(a, b) < k_epsilon;
    }

    // Whether @p lines holds the segment between @p a and @p b, in either direction.
    bool has_segment(std::span<const dd::line_segment> lines, const math::vec3& a, const math::vec3& b)
    {
        for (const dd::line_segment& line : lines)
        {
            if ((near(line.from, a) && near(line.to, b)) || (near(line.from, b) && near(line.to, a)))
            {
                return true;
            }
        }
        return false;
    }
} // namespace

TEST_CASE("debug draw: the list keeps on-top and depth-tested segments apart, in recording order")
{
    dd::draw_list list;
    list.add_line(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, k_white, 0.0f, false);
    list.add_line(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}, k_white, 0.0f, true);
    list.add_line(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}, k_white, 0.0f, false);

    const std::span<const dd::line_segment> on_top = list.lines(false);
    const std::span<const dd::line_segment> depth_tested = list.lines(true);
    REQUIRE(on_top.size() == 2);
    REQUIRE(depth_tested.size() == 1);
    CHECK(on_top[0].to == math::vec3{1.0f, 0.0f, 0.0f});
    CHECK(on_top[1].to == math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(depth_tested[0].to == math::vec3{0.0f, 1.0f, 0.0f});
}

TEST_CASE("debug draw: an entry with no duration lives until the next tick ages it")
{
    dd::draw_list list;
    list.add_line(math::vec3{}, math::vec3{1.0f, 0.0f, 0.0f}, k_white, 0.0f, false);
    list.add_text(math::vec3{}, "label", k_white, 0.0f);
    CHECK(list.lines(false).size() == 1);
    CHECK(list.texts().size() == 1);

    // Even a tick that advances no game time (a paused frame) drops it.
    list.advance(0.0f);
    CHECK(list.lines(false).empty());
    CHECK(list.texts().empty());
}

TEST_CASE("debug draw: an entry with a duration lives until that much game time has passed")
{
    dd::draw_list list;
    list.add_line(math::vec3{}, math::vec3{1.0f, 0.0f, 0.0f}, k_white, 0.5f, true);
    list.add_line(math::vec3{}, math::vec3{0.0f, 1.0f, 0.0f}, k_white, 0.0f, true);
    list.add_text(math::vec3{}, "lasting", k_white, 0.5f);

    list.advance(0.25f);
    REQUIRE(list.lines(true).size() == 1);
    CHECK(list.lines(true)[0].to == math::vec3{1.0f, 0.0f, 0.0f});
    CHECK(list.lines(true)[0].remaining == doctest::Approx(0.25f));
    REQUIRE(list.texts().size() == 1);
    CHECK(list.texts()[0].text == "lasting");

    // Paused: no time passes, so nothing with time left expires.
    list.advance(0.0f);
    CHECK(list.lines(true).size() == 1);

    list.advance(0.25f);
    CHECK(list.lines(true).empty());
    CHECK(list.texts().empty());
}

TEST_CASE("debug draw: a negative duration draws for one frame, like no duration")
{
    dd::draw_list list;
    list.add_line(math::vec3{}, math::vec3{1.0f, 0.0f, 0.0f}, k_white, -3.0f, false);
    REQUIRE(list.lines(false).size() == 1);
    CHECK(list.lines(false)[0].remaining == 0.0f);
    list.advance(0.0f);
    CHECK(list.lines(false).empty());
}

TEST_CASE("debug draw: clear drops every entry")
{
    dd::draw_list list;
    list.add_line(math::vec3{}, math::vec3{1.0f, 0.0f, 0.0f}, k_white, 10.0f, false);
    list.add_line(math::vec3{}, math::vec3{1.0f, 0.0f, 0.0f}, k_white, 10.0f, true);
    list.add_text(math::vec3{}, "label", k_white, 10.0f);
    list.clear();
    CHECK(list.lines(false).empty());
    CHECK(list.lines(true).empty());
    CHECK(list.texts().empty());
}

TEST_CASE("debug draw: a box records its twelve edges, placed by the transform")
{
    const math::aabb bounds{math::vec3{-1.0f, -2.0f, -3.0f}, math::vec3{1.0f, 2.0f, 3.0f}};

    dd::draw_list list;
    dd::detail::add_box(list, bounds, math::mat4{}, k_grey, 0.0f, true);
    const std::span<const dd::line_segment> lines = list.lines(true);
    REQUIRE(lines.size() == 12);
    CHECK(has_segment(lines, math::vec3{-1.0f, -2.0f, -3.0f}, math::vec3{1.0f, -2.0f, -3.0f}));
    CHECK(has_segment(lines, math::vec3{-1.0f, -2.0f, -3.0f}, math::vec3{-1.0f, 2.0f, -3.0f}));
    CHECK(has_segment(lines, math::vec3{-1.0f, -2.0f, -3.0f}, math::vec3{-1.0f, -2.0f, 3.0f}));
    CHECK(has_segment(lines, math::vec3{1.0f, 2.0f, 3.0f}, math::vec3{-1.0f, 2.0f, 3.0f}));
    for (const dd::line_segment& line : lines)
    {
        // Every edge runs along one axis, so it is one of the box's three extents long.
        const float length = math::distance(line.from, line.to);
        const bool is_edge = std::abs(length - 2.0f) < k_epsilon || std::abs(length - 4.0f) < k_epsilon ||
                             std::abs(length - 6.0f) < k_epsilon;
        CHECK(is_edge);
        CHECK(line.color == k_grey);
    }

    dd::draw_list moved;
    dd::detail::add_box(moved, bounds, math::translate(math::vec3{10.0f, 0.0f, 0.0f}), k_grey, 0.0f, false);
    REQUIRE(moved.lines(false).size() == 12);
    CHECK(has_segment(moved.lines(false), math::vec3{9.0f, -2.0f, -3.0f}, math::vec3{11.0f, -2.0f, -3.0f}));
}

TEST_CASE("debug draw: a sphere records three great circles on its radius")
{
    const math::vec3 center{1.0f, 2.0f, 3.0f};
    dd::draw_list list;
    dd::detail::add_sphere(list, center, 2.0f, k_white, 0.0f, false);
    const std::span<const dd::line_segment> lines = list.lines(false);
    REQUIRE(lines.size() == 3 * 24);
    for (const dd::line_segment& line : lines)
    {
        CHECK(math::distance(line.from, center) == doctest::Approx(2.0f));
        CHECK(math::distance(line.to, center) == doctest::Approx(2.0f));
    }
    // Each circle closes: its last segment ends where its first one starts.
    for (std::size_t circle = 0; circle < 3; ++circle)
    {
        CHECK(near(lines[circle * 24 + 23].to, lines[circle * 24].from));
    }
}

TEST_CASE("debug draw: axes record +X red, +Y green and +Z blue from the transform's origin")
{
    dd::draw_list list;
    dd::detail::add_axes(list, math::translate(math::vec3{1.0f, 1.0f, 1.0f}), 2.0f, 0.0f, false);
    const std::span<const dd::line_segment> lines = list.lines(false);
    REQUIRE(lines.size() == 3);
    CHECK(near(lines[0].from, math::vec3{1.0f, 1.0f, 1.0f}));
    CHECK(near(lines[0].to, math::vec3{3.0f, 1.0f, 1.0f}));
    CHECK(lines[0].color == math::vec3{1.0f, 0.0f, 0.0f});
    CHECK(near(lines[1].to, math::vec3{1.0f, 3.0f, 1.0f}));
    CHECK(lines[1].color == math::vec3{0.0f, 1.0f, 0.0f});
    CHECK(near(lines[2].to, math::vec3{1.0f, 1.0f, 3.0f}));
    CHECK(lines[2].color == math::vec3{0.0f, 0.0f, 1.0f});
}

TEST_CASE("debug draw: a grid with an even division count runs its centre lines through the origin")
{
    const math::vec3 center_color{1.0f, 0.0f, 0.0f};
    dd::draw_list list;
    dd::detail::add_grid(list, math::mat4{}, 4.0f, 4, k_grey, center_color, 0.0f, true);
    const std::span<const dd::line_segment> lines = list.lines(true);
    // Five lines per axis, each recorded once parallel to X and once parallel to Y.
    REQUIRE(lines.size() == 10);
    std::size_t centre_lines = 0;
    for (const dd::line_segment& line : lines)
    {
        CHECK(line.from.z == 0.0f);
        CHECK(math::distance(line.from, line.to) == doctest::Approx(4.0f));
        if (line.color == center_color)
        {
            ++centre_lines;
            CHECK((line.from.x == 0.0f || line.from.y == 0.0f));
        }
    }
    CHECK(centre_lines == 2);
    CHECK(has_segment(lines, math::vec3{-2.0f, 0.0f, 0.0f}, math::vec3{2.0f, 0.0f, 0.0f}));
    CHECK(has_segment(lines, math::vec3{-2.0f, -2.0f, 0.0f}, math::vec3{-2.0f, 2.0f, 0.0f}));
}

TEST_CASE("debug draw: a grid with an odd division count adds centre lines to the spaced ones")
{
    const math::vec3 center_color{1.0f, 0.0f, 0.0f};
    dd::draw_list list;
    dd::detail::add_grid(list, math::mat4{}, 3.0f, 3, k_grey, center_color, 0.0f, false);
    const std::span<const dd::line_segment> lines = list.lines(false);
    // Four spaced lines and the centre line per axis, each in both directions.
    REQUIRE(lines.size() == 10);
    std::size_t centre_lines = 0;
    for (const dd::line_segment& line : lines)
    {
        centre_lines += line.color == center_color ? 1u : 0u;
    }
    CHECK(centre_lines == 2);
    CHECK(has_segment(lines, math::vec3{-1.5f, -0.5f, 0.0f}, math::vec3{1.5f, -0.5f, 0.0f}));
    CHECK(has_segment(lines, math::vec3{0.0f, -1.5f, 0.0f}, math::vec3{0.0f, 1.5f, 0.0f}));

    // Fewer than one division draws one cell.
    dd::draw_list single;
    dd::detail::add_grid(single, math::mat4{}, 2.0f, 0, k_grey, center_color, 0.0f, false);
    CHECK(single.lines(false).size() == 6);
}

TEST_CASE("debug draw: a frustum records the edges between the unprojected near and far corners")
{
    // An orthographic volume maps straight back to its box.
    const math::mat4 projection = math::ortho(-1.0f, 1.0f, -2.0f, 2.0f, 1.0f, 5.0f);
    dd::draw_list list;
    dd::detail::add_frustum(list, projection, k_white, 0.0f, false);
    const std::span<const dd::line_segment> lines = list.lines(false);
    REQUIRE(lines.size() == 12);
    // The view looks down -Z: the near plane at z = -1, the far plane at z = -5.
    CHECK(has_segment(lines, math::vec3{-1.0f, -2.0f, -1.0f}, math::vec3{1.0f, -2.0f, -1.0f}));
    CHECK(has_segment(lines, math::vec3{-1.0f, -2.0f, -1.0f}, math::vec3{-1.0f, -2.0f, -5.0f}));
    CHECK(has_segment(lines, math::vec3{1.0f, 2.0f, -5.0f}, math::vec3{-1.0f, 2.0f, -5.0f}));

    // A perspective volume widens towards the far plane.
    dd::draw_list wide;
    dd::detail::add_frustum(wide, math::perspective(math::half_pi, 1.0f, 1.0f, 10.0f), k_white, 0.0f, false);
    const std::span<const dd::line_segment> wide_lines = wide.lines(false);
    REQUIRE(wide_lines.size() == 12);
    CHECK(has_segment(wide_lines, math::vec3{-1.0f, -1.0f, -1.0f}, math::vec3{1.0f, -1.0f, -1.0f}));
    CHECK(has_segment(wide_lines, math::vec3{-10.0f, -10.0f, -10.0f}, math::vec3{10.0f, -10.0f, -10.0f}));
}

TEST_CASE("debug draw: an arrow records its shaft and four barbs at the tip")
{
    const math::vec3 from{0.0f, 0.0f, 0.0f};
    const math::vec3 to{0.0f, 0.0f, 5.0f};
    dd::draw_list list;
    dd::detail::add_arrow(list, from, to, k_white, 0.0f, true);
    const std::span<const dd::line_segment> lines = list.lines(true);
    REQUIRE(lines.size() == 5);
    CHECK(lines[0].from == from);
    CHECK(lines[0].to == to);
    for (std::size_t i = 1; i < lines.size(); ++i)
    {
        // Each barb runs back from the tip to the ring around the shaft a fifth of the arrow below it.
        CHECK(lines[i].from == to);
        CHECK(lines[i].to.z == doctest::Approx(4.0f));
        CHECK(math::length(math::vec3{lines[i].to.x, lines[i].to.y, 0.0f}) == doctest::Approx(0.5f));
    }

    // A zero-length arrow is its shaft alone.
    dd::draw_list empty;
    dd::detail::add_arrow(empty, from, from, k_white, 0.0f, true);
    CHECK(empty.lines(true).size() == 1);
}

TEST_CASE("debug draw: the functions record into the world's list in tools builds only")
{
    rendering_engine::render_world world;
    dd::line(world, math::vec3{}, math::vec3{1.0f, 0.0f, 0.0f}, k_white);
    dd::box(world, math::aabb{math::vec3{-1.0f, -1.0f, -1.0f}, math::vec3{1.0f, 1.0f, 1.0f}}, k_white, 1.0f, true);
    dd::axes(world, math::mat4{});
    dd::text(world, math::vec3{}, "label", k_white);

    const dd::draw_list& list = world.debug_draw_list();
    if constexpr (dd::enabled)
    {
        CHECK(list.lines(false).size() == 1 + 3);
        CHECK(list.lines(true).size() == 12);
        CHECK(list.texts().size() == 1);
    }
    else
    {
        CHECK(list.lines(false).empty());
        CHECK(list.lines(true).empty());
        CHECK(list.texts().empty());
    }
}
