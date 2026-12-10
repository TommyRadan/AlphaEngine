// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/shape.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/widgets.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    constexpr float pi = 3.14159265358979f;
    const assets::color white{255, 255, 255, 255};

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

    float cross(math::vec2 a, math::vec2 b)
    {
        return a.x * b.y - a.y * b.x;
    }

    // Whether any triangle of @p mesh covers @p point, whichever way it winds.
    bool covered(const ui::shape_mesh& mesh, math::vec2 point)
    {
        for (std::size_t index = 0; index + 2 < mesh.indices.size(); index += 3)
        {
            const math::vec2 a = mesh.vertices[mesh.indices[index]].position;
            const math::vec2 b = mesh.vertices[mesh.indices[index + 1]].position;
            const math::vec2 c = mesh.vertices[mesh.indices[index + 2]].position;
            const float ab = cross(b - a, point - a);
            const float bc = cross(c - b, point - b);
            const float ca = cross(a - c, point - c);
            if ((ab >= 0.0f && bc >= 0.0f && ca >= 0.0f) || (ab <= 0.0f && bc <= 0.0f && ca <= 0.0f))
            {
                return true;
            }
        }
        return false;
    }

    // Checks @p mesh covers every point of a grid over @p size whose signed distance from the shape is below
    // -@p margin and none whose distance is above @p margin; returns how many points it checked.
    int check_coverage(const ui::shape_mesh& mesh,
                       math::vec2 size,
                       const std::function<float(math::vec2)>& distance,
                       float margin)
    {
        int checked = 0;
        for (int y = -4; y <= 44; ++y)
        {
            for (int x = -4; x <= 44; ++x)
            {
                const math::vec2 point{(static_cast<float>(x) + 0.37f) * size.x / 40.0f,
                                       (static_cast<float>(y) + 0.61f) * size.y / 40.0f};
                const float d = distance(point);
                if (std::abs(d) < margin)
                {
                    continue;
                }
                CAPTURE(point.x);
                CAPTURE(point.y);
                CAPTURE(d);
                CHECK(covered(mesh, point) == (d < 0.0f));
                ++checked;
            }
        }
        return checked;
    }

    float rounded_rect_distance(math::vec2 point, math::vec2 low, math::vec2 high, float radius)
    {
        const math::vec2 center = (low + high) * 0.5f;
        const math::vec2 half = (high - low) * 0.5f;
        const float qx = std::abs(point.x - center.x) - half.x + radius;
        const float qy = std::abs(point.y - center.y) - half.y + radius;
        const float ox = std::max(qx, 0.0f);
        const float oy = std::max(qy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - radius;
    }

    float segment_distance(math::vec2 point, math::vec2 a, math::vec2 b)
    {
        const math::vec2 ab = b - a;
        const float t =
            std::clamp(((point.x - a.x) * ab.x + (point.y - a.y) * ab.y) / (ab.x * ab.x + ab.y * ab.y), 0.0f, 1.0f);
        const math::vec2 nearest = a + ab * t;
        return std::hypot(point.x - nearest.x, point.y - nearest.y);
    }

    // Whether @p point lies inside the polygon @p points, by the crossings of a ray.
    bool in_polygon(math::vec2 point, const std::vector<math::vec2>& points)
    {
        bool inside = false;
        for (std::size_t index = 0, last = points.size() - 1; index < points.size(); last = index++)
        {
            const math::vec2 a = points[index];
            const math::vec2 b = points[last];
            if ((a.y > point.y) != (b.y > point.y) && point.x < (b.x - a.x) * (point.y - a.y) / (b.y - a.y) + a.x)
            {
                inside = !inside;
            }
        }
        return inside;
    }

    ui::shape_paint fill_only()
    {
        ui::shape_paint paint;
        paint.fill = white;
        return paint;
    }

    ui::shape_paint stroke_only(float width)
    {
        ui::shape_paint paint;
        paint.stroke = white;
        paint.stroke_width = width;
        return paint;
    }
} // namespace

TEST_CASE("ui shape: shapes are read from a stylesheet")
{
    const ui::computed_style ring = style_of("shape: arc; arc-start: -90deg; arc-sweep: 0.75turn; shape-value: 40%; "
                                             "stroke-linecap: round;");
    CHECK(ring.shape.kind == ui::style_shape::shape_kind::arc);
    CHECK(ring.shape.arc_start == doctest::Approx(-pi * 0.5f));
    CHECK(ring.shape.arc_sweep == doctest::Approx(1.5f * pi));
    CHECK(ring.shape.value == doctest::Approx(0.4f));
    CHECK(ring.shape.cap == ui::style_shape::line_cap::round);

    const ui::computed_style star = style_of("shape: polygon; shape-points: 0.5 0, 100% 1, 0 100%;");
    CHECK(star.shape.kind == ui::style_shape::shape_kind::polygon);
    REQUIRE(star.shape.points.size() == 3);
    CHECK(star.shape.points[1].x == 1.0f);
    CHECK(star.shape.points[2].y == 1.0f);
    CHECK(style_of("shape-value: 2;").shape.value == 1.0f);
    CHECK(style_of("").shape.kind == ui::style_shape::shape_kind::none);

    for (const char* bad :
         {"shape: star;", "shape-points: 0 0 1;", "shape-points: 0 x;", "arc-start: 90;", "stroke-linecap: pointy;"})
    {
        CAPTURE(bad);
        std::string error;
        CHECK_FALSE(ui::parse_stylesheet(std::string{"panel { "} + bad + " }", error).has_value());
    }
}

TEST_CASE("ui shape: a filled shape's triangles cover the shape and nothing outside it")
{
    const math::vec2 size{120.0f, 80.0f};
    ui::style_shape shape;

    SUBCASE("a rounded rect")
    {
        shape.kind = ui::style_shape::shape_kind::rect;
        ui::shape_paint paint = fill_only();
        paint.corner_radius = 24.0f;
        const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, paint, 0.0f);
        CHECK(check_coverage(
                  mesh,
                  size,
                  [&](math::vec2 p) { return rounded_rect_distance(p, math::vec2{0.0f, 0.0f}, size, 24.0f); },
                  0.3f) > 1000);
    }
    SUBCASE("an ellipse")
    {
        shape.kind = ui::style_shape::shape_kind::ellipse;
        const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, fill_only(), 0.0f);
        // The ellipse's implicit value scaled to roughly pixels near its outline.
        const auto distance = [&](math::vec2 p)
        {
            const float x = (p.x - 60.0f) / 60.0f;
            const float y = (p.y - 40.0f) / 40.0f;
            return (std::sqrt(x * x + y * y) - 1.0f) * 40.0f;
        };
        CHECK(check_coverage(mesh, size, distance, 0.3f) > 1000);
    }
    SUBCASE("a concave polygon")
    {
        shape.kind = ui::style_shape::shape_kind::polygon;
        // An arrow pointing right: concave where the shaft meets the head.
        shape.points = {math::vec2{0.0f, 0.3f},
                        math::vec2{0.6f, 0.3f},
                        math::vec2{0.6f, 0.0f},
                        math::vec2{1.0f, 0.5f},
                        math::vec2{0.6f, 1.0f},
                        math::vec2{0.6f, 0.7f},
                        math::vec2{0.0f, 0.7f}};
        std::vector<math::vec2> outline;
        for (const math::vec2& point : shape.points)
        {
            outline.push_back(point * size);
        }
        const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, fill_only(), 0.0f);
        CHECK(mesh.indices.size() == 3 * (outline.size() - 2));
        const auto distance = [&](math::vec2 p)
        {
            float nearest = 1e9f;
            for (std::size_t index = 0; index < outline.size(); ++index)
            {
                nearest = std::min(nearest, segment_distance(p, outline[index], outline[(index + 1) % outline.size()]));
            }
            return in_polygon(p, outline) ? -nearest : nearest;
        };
        CHECK(check_coverage(mesh, size, distance, 0.05f) > 1000);
    }
}

TEST_CASE("ui shape: a stroke is as wide as asked, inside a closed shape's box and centred on a line")
{
    const math::vec2 size{120.0f, 80.0f};
    ui::style_shape shape;

    SUBCASE("a rect's border, inside its box")
    {
        shape.kind = ui::style_shape::shape_kind::rect;
        ui::shape_paint paint = stroke_only(6.0f);
        paint.corner_radius = 16.0f;
        const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, paint, 0.0f);
        // The band between the box's outline and 6 pixels inside it.
        const auto distance = [&](math::vec2 p)
        {
            const float d = rounded_rect_distance(p, math::vec2{0.0f, 0.0f}, size, 16.0f);
            return std::max(d, -6.0f - d);
        };
        CHECK(check_coverage(mesh, size, distance, 0.3f) > 1000);
    }
    SUBCASE("a line, its ends cut square")
    {
        shape.kind = ui::style_shape::shape_kind::line;
        shape.points = {math::vec2{0.1f, 0.2f}, math::vec2{0.5f, 0.5f}, math::vec2{0.9f, 0.3f}};
        const math::vec2 a = shape.points[0] * size;
        const math::vec2 b = shape.points[1] * size;
        const math::vec2 c = shape.points[2] * size;
        const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, stroke_only(8.0f), 0.0f);
        // Within half the width of either segment, and not past either end along it.
        const auto distance = [&](math::vec2 p)
        {
            const auto beyond = [](math::vec2 point, math::vec2 end, math::vec2 from)
            {
                const math::vec2 along = end - from;
                const float length = std::hypot(along.x, along.y);
                return ((point.x - end.x) * along.x + (point.y - end.y) * along.y) / length;
            };
            const float band = std::min(segment_distance(p, a, b), segment_distance(p, b, c)) - 4.0f;
            return std::max({band, beyond(p, a, b), beyond(p, c, b)});
        };
        CHECK(check_coverage(mesh, size, distance, 0.3f) > 1000);
    }
    SUBCASE("a line, its ends rounded")
    {
        shape.kind = ui::style_shape::shape_kind::line;
        shape.cap = ui::style_shape::line_cap::round;
        shape.points = {math::vec2{0.2f, 0.5f}, math::vec2{0.8f, 0.5f}};
        const math::vec2 a = shape.points[0] * size;
        const math::vec2 b = shape.points[1] * size;
        const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, stroke_only(10.0f), 0.0f);
        CHECK(check_coverage(mesh, size, [&](math::vec2 p) { return segment_distance(p, a, b) - 5.0f; }, 0.3f) > 1000);
    }
}

TEST_CASE("ui shape: an arc draws the share of its sweep its value asks for, its ends cut or rounded")
{
    const math::vec2 size{100.0f, 100.0f};
    const math::vec2 center{50.0f, 50.0f};
    ui::style_shape shape;
    shape.kind = ui::style_shape::shape_kind::arc;
    shape.arc_start = 0.0f;
    shape.arc_sweep = 1.5f * pi;
    shape.value = 0.5f;
    // The ring's centre line lies half the stroke inside the box: radius 45 for a stroke of 10.
    const auto at = [&](float angle, float radius)
    { return center + math::vec2{std::sin(angle) * radius, -std::cos(angle) * radius}; };
    const float end = 0.75f * pi;

    const ui::shape_mesh butt = ui::tessellate_shape(shape, size, stroke_only(10.0f), 0.0f);
    CHECK(covered(butt, at(0.1f, 45.0f)));
    CHECK(covered(butt, at(0.5f * pi, 41.0f)));
    CHECK(covered(butt, at(0.5f * pi, 49.0f)));
    CHECK_FALSE(covered(butt, at(0.5f * pi, 39.0f)));
    CHECK_FALSE(covered(butt, at(0.5f * pi, 51.0f)));
    CHECK(covered(butt, at(end - 0.02f, 45.0f)));
    // Past its end and before its start by more than a pixel, nothing.
    CHECK_FALSE(covered(butt, at(end + 0.05f, 45.0f)));
    CHECK_FALSE(covered(butt, at(-0.05f, 45.0f)));
    CHECK_FALSE(covered(butt, at(pi, 45.0f)));

    // A round end reaches half the width past it along the ring, and no further.
    shape.cap = ui::style_shape::line_cap::round;
    const ui::shape_mesh round = ui::tessellate_shape(shape, size, stroke_only(10.0f), 0.0f);
    const math::vec2 tip = at(end, 45.0f);
    const math::vec2 forward{std::cos(end), std::sin(end)};
    CHECK(covered(round, tip + forward * 4.5f));
    CHECK_FALSE(covered(round, tip + forward * 5.5f));
    CHECK(covered(round, at(-0.05f, 45.0f)));

    // A whole turn is a ring with no ends; nothing at all for a value of 0.
    shape.value = 1.0f;
    shape.arc_sweep = 2.0f * pi;
    const ui::shape_mesh ring = ui::tessellate_shape(shape, size, stroke_only(10.0f), 0.0f);
    for (int step = 0; step < 16; ++step)
    {
        CHECK(covered(ring, at(static_cast<float>(step) * pi / 8.0f, 45.0f)));
    }
    CHECK_FALSE(covered(ring, center));
    shape.value = 0.0f;
    CHECK(ui::tessellate_shape(shape, size, stroke_only(10.0f), 0.0f).indices.empty());
}

TEST_CASE("ui shape: a fringe fades every edge across a pixel and stays within half a pixel of it")
{
    const math::vec2 size{80.0f, 80.0f};
    ui::style_shape shape;
    shape.kind = ui::style_shape::shape_kind::ellipse;
    ui::shape_paint paint;
    paint.fill = white;
    paint.stroke = assets::color{255, 0, 0, 255};
    paint.stroke_width = 4.0f;
    const ui::shape_mesh mesh = ui::tessellate_shape(shape, size, paint, 1.0f);
    REQUIRE_FALSE(mesh.vertices.empty());
    bool faded = false;
    for (const ui::shape_vertex& vertex : mesh.vertices)
    {
        const float distance = std::hypot(vertex.position.x - 40.0f, vertex.position.y - 40.0f) - 40.0f;
        CHECK(distance < 0.55f);
        faded = faded || vertex.color.a == 0;
    }
    CHECK(faded);
    // No chord strays more than a quarter pixel from its arc.
    for (const float radius : {2.0f, 40.0f, 400.0f})
    {
        const int segments = ui::arc_segments(radius, 2.0f * pi);
        CHECK(radius * (1.0f - std::cos(pi / static_cast<float>(segments))) <= 0.25f);
    }
    CHECK(ui::arc_segments(0.1f, pi) == 1);
}

TEST_CASE("ui shape: a shape widget draws its shape as triangles and its value turns a ring")
{
    rendering_engine::gpu::backend::null::null_device device;
    ui::panel panel{device, nullptr, math::vec2{64.0f, 64.0f}};
    panel.set_border(6.0f, white);
    const rendering_engine::ui_element_data box = panel.capture();
    REQUIRE(box.groups.size() == 1);
    CHECK(box.groups[0].vertices.size() == 4);

    ui::style_shape ring;
    ring.kind = ui::style_shape::shape_kind::arc;
    ring.value = 0.25f;
    panel.set_color(assets::color{0, 0, 0, 0});
    panel.set_shape(ring);
    const rendering_engine::ui_element_data drawn = panel.capture();
    REQUIRE(drawn.groups.size() == 1);
    const std::vector<rendering_engine::ui_vertex>& vertices = drawn.groups[0].vertices;
    REQUIRE(vertices.size() > 4);
    REQUIRE(vertices.size() % 4 == 0);
    for (std::size_t index = 0; index < vertices.size(); index += 4)
    {
        // Each triangle repeats its last corner, and draws unshaped.
        CHECK(vertices[index + 3].corner_offset == vertices[index + 2].corner_offset);
        CHECK(vertices[index].shape.x == 0.0f);
        CHECK(vertices[index].gradient.x == 0.0f);
    }

    // A document's shape widget takes its value as the share of its sweep.
    ui::widget widget;
    widget.kind = ui::widget_kind::shape;
    widget.name = "ring";
    widget.value = 0.6f;
    CHECK(ui::set_widget_value(widget, 1.5f));
    CHECK(ui::widget_value(widget) == 1.0f);
    REQUIRE_FALSE(widget.inline_style.empty());
    CHECK(widget.inline_style.back().property == "shape-value");
    CHECK(widget.inline_style.back().value == "100%");
    CHECK(ui::kind_from_name("shape") == ui::widget_kind::shape);
}
