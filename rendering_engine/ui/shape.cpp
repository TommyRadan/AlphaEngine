// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/shape.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace rendering_engine::ui
{
    namespace
    {
        namespace math = core::math;

        constexpr float pi = 3.14159265358979f;

        float cross(math::vec2 a, math::vec2 b)
        {
            return a.x * b.y - a.y * b.x;
        }

        float length_of(math::vec2 v)
        {
            return std::sqrt(v.x * v.x + v.y * v.y);
        }

        math::vec2 normalized(math::vec2 v)
        {
            const float length = length_of(v);
            return length > 0.0f ? v / length : math::vec2{0.0f, 0.0f};
        }

        // A point of the ellipse about @p center with @p radii at @p angle, clockwise from up.
        math::vec2 on_ellipse(math::vec2 center, math::vec2 radii, float angle)
        {
            return center + math::vec2{std::sin(angle) * radii.x, -std::cos(angle) * radii.y};
        }

        // Appends the arc of the ellipse from @p start through @p sweep to @p out, both ends included.
        void append_arc(std::vector<math::vec2>& out, math::vec2 center, math::vec2 radii, float start, float sweep)
        {
            const int segments = arc_segments(std::max(radii.x, radii.y), std::abs(sweep));
            for (int index = 0; index <= segments; ++index)
            {
                out.push_back(on_ellipse(
                    center, radii, start + sweep * static_cast<float>(index) / static_cast<float>(segments)));
            }
        }

        // @p points without repeats, nor a last point that repeats the first of a closed path.
        std::vector<math::vec2> distinct(const std::vector<math::vec2>& points, bool closed)
        {
            std::vector<math::vec2> out;
            for (const math::vec2& point : points)
            {
                if (out.empty() || length_of(point - out.back()) > 1e-4f)
                {
                    out.push_back(point);
                }
            }
            while (closed && out.size() > 1 && length_of(out.back() - out.front()) <= 1e-4f)
            {
                out.pop_back();
            }
            return out;
        }

        // Twice the signed area of a closed path: positive where its points turn anticlockwise with y up.
        float signed_area(const std::vector<math::vec2>& points)
        {
            float area = 0.0f;
            for (std::size_t index = 0; index < points.size(); ++index)
            {
                area += cross(points[index], points[(index + 1) % points.size()]);
            }
            return area;
        }

        // The offset of each point of a path to its left side (its right for a negative distance), per unit of
        // distance: the miter of its two segments, held to the miter limit, or its one segment's normal at an end.
        std::vector<math::vec2> miters(const std::vector<math::vec2>& points, bool closed)
        {
            const std::size_t count = points.size();
            std::vector<math::vec2> out(count, math::vec2{0.0f, 0.0f});
            const auto normal = [](math::vec2 from, math::vec2 to)
            {
                const math::vec2 direction = normalized(to - from);
                return math::vec2{direction.y, -direction.x};
            };
            for (std::size_t index = 0; index < count; ++index)
            {
                const bool has_before = closed || index > 0;
                const bool has_after = closed || index + 1 < count;
                const math::vec2 before =
                    has_before ? normal(points[(index + count - 1) % count], points[index]) : math::vec2{0.0f, 0.0f};
                const math::vec2 after =
                    has_after ? normal(points[index], points[(index + 1) % count]) : math::vec2{0.0f, 0.0f};
                if (!has_before || !has_after)
                {
                    out[index] = has_before ? before : after;
                    continue;
                }
                const math::vec2 sum = before + after;
                const float sum_length = length_of(sum);
                if (sum_length < 1e-4f)
                {
                    out[index] = before;
                    continue;
                }
                const math::vec2 direction = sum / sum_length;
                const float along = std::max(direction.x * before.x + direction.y * before.y, 1.0f / miter_limit);
                out[index] = direction / along;
            }
            return out;
        }

        std::vector<math::vec2>
        offset(const std::vector<math::vec2>& points, const std::vector<math::vec2>& miter, float distance)
        {
            std::vector<math::vec2> out(points.size());
            for (std::size_t index = 0; index < points.size(); ++index)
            {
                out[index] = points[index] + miter[index] * distance;
            }
            return out;
        }

        assets::color with_alpha(assets::color color, float alpha)
        {
            color.a =
                static_cast<std::uint8_t>(std::lround(static_cast<float>(color.a) * std::clamp(alpha, 0.0f, 1.0f)));
            return color;
        }

        std::uint32_t add_vertex(shape_mesh& mesh, math::vec2 position, const assets::color& color)
        {
            mesh.vertices.push_back(shape_vertex{position, color});
            return static_cast<std::uint32_t>(mesh.vertices.size() - 1);
        }

        void add_triangle(shape_mesh& mesh, std::uint32_t a, std::uint32_t b, std::uint32_t c)
        {
            mesh.indices.push_back(a);
            mesh.indices.push_back(b);
            mesh.indices.push_back(c);
        }

        // Joins two rows of the same length into quads, @p closed wrapping the last point to the first.
        void add_band(shape_mesh& mesh,
                      const std::vector<math::vec2>& first,
                      const assets::color& first_color,
                      const std::vector<math::vec2>& second,
                      const assets::color& second_color,
                      bool closed)
        {
            const std::size_t count = first.size();
            if (count < 2)
            {
                return;
            }
            const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
            for (std::size_t index = 0; index < count; ++index)
            {
                add_vertex(mesh, first[index], first_color);
                add_vertex(mesh, second[index], second_color);
            }
            const std::size_t quads = closed ? count : count - 1;
            for (std::size_t index = 0; index < quads; ++index)
            {
                const auto a = static_cast<std::uint32_t>(base + 2 * index);
                const auto b = static_cast<std::uint32_t>(base + 2 * ((index + 1) % count));
                add_triangle(mesh, a, b, b + 1);
                add_triangle(mesh, a, b + 1, a + 1);
            }
        }

        // Whether @p point lies in the triangle @p a, @p b, @p c (anticlockwise, y up), its edges included.
        bool in_triangle(math::vec2 point, math::vec2 a, math::vec2 b, math::vec2 c)
        {
            return cross(b - a, point - a) >= 0.0f && cross(c - b, point - b) >= 0.0f &&
                   cross(a - c, point - c) >= 0.0f;
        }

        // Triangulates the simple polygon @p points (anticlockwise, y up) by clipping ears, a fan when it is convex.
        void triangulate(shape_mesh& mesh, const std::vector<math::vec2>& points, const assets::color& color)
        {
            const std::size_t count = points.size();
            if (count < 3)
            {
                return;
            }
            const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
            for (const math::vec2& point : points)
            {
                add_vertex(mesh, point, color);
            }
            bool convex = true;
            for (std::size_t index = 0; index < count && convex; ++index)
            {
                convex = cross(points[(index + 1) % count] - points[index],
                               points[(index + 2) % count] - points[(index + 1) % count]) >= 0.0f;
            }
            if (convex)
            {
                for (std::size_t index = 1; index + 1 < count; ++index)
                {
                    add_triangle(mesh,
                                 base,
                                 base + static_cast<std::uint32_t>(index),
                                 base + static_cast<std::uint32_t>(index + 1));
                }
                return;
            }
            std::vector<std::size_t> remaining(count);
            for (std::size_t index = 0; index < count; ++index)
            {
                remaining[index] = index;
            }
            std::size_t misses = 0;
            std::size_t at = 0;
            while (remaining.size() > 3 && misses < remaining.size())
            {
                const std::size_t size = remaining.size();
                const std::size_t previous = remaining[(at + size - 1) % size];
                const std::size_t current = remaining[at % size];
                const std::size_t next = remaining[(at + 1) % size];
                const math::vec2 a = points[previous];
                const math::vec2 b = points[current];
                const math::vec2 c = points[next];
                bool ear = cross(b - a, c - b) > 0.0f;
                for (std::size_t other = 0; other < size && ear; ++other)
                {
                    const std::size_t vertex = remaining[other];
                    if (vertex != previous && vertex != current && vertex != next)
                    {
                        ear = !in_triangle(points[vertex], a, b, c);
                    }
                }
                if (ear)
                {
                    add_triangle(mesh,
                                 base + static_cast<std::uint32_t>(previous),
                                 base + static_cast<std::uint32_t>(current),
                                 base + static_cast<std::uint32_t>(next));
                    remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(at % size));
                    misses = 0;
                }
                else
                {
                    ++at;
                    ++misses;
                }
                at %= remaining.size();
            }
            if (remaining.size() == 3)
            {
                add_triangle(mesh,
                             base + static_cast<std::uint32_t>(remaining[0]),
                             base + static_cast<std::uint32_t>(remaining[1]),
                             base + static_cast<std::uint32_t>(remaining[2]));
            }
        }

        // The cap at the end of an open stroke's rows: @p tip the path's end, @p out the direction it leaves in,
        // @p normal its left side; points from the left row's end around to the right row's at @p radius.
        std::vector<math::vec2> round_cap(math::vec2 tip, math::vec2 out, math::vec2 normal, float radius, int segments)
        {
            std::vector<math::vec2> points;
            for (int index = 1; index < segments; ++index)
            {
                const float angle = pi * static_cast<float>(index) / static_cast<float>(segments);
                points.push_back(tip + (normal * std::cos(angle) + out * std::sin(angle)) * radius);
            }
            return points;
        }
    } // namespace

    int arc_segments(float radius, float angle)
    {
        if (radius <= 0.25f || angle <= 0.0f)
        {
            return 1;
        }
        const float step = 2.0f * std::acos(std::max(1.0f - 0.25f / radius, -1.0f));
        return std::clamp(static_cast<int>(std::ceil(angle / std::max(step, 1e-3f))), 1, 256);
    }

    shape_path shape_outline(const style_shape& shape, math::vec2 size, float corner_radius, float inset)
    {
        shape_path path;
        const math::vec2 center = size * 0.5f;
        switch (shape.kind)
        {
        case style_shape::shape_kind::none:
        case style_shape::shape_kind::rect:
        {
            path.closed = true;
            const math::vec2 low{inset, inset};
            const math::vec2 high = size - math::vec2{inset, inset};
            if (high.x <= low.x || high.y <= low.y)
            {
                return path;
            }
            const float radius =
                std::min(std::max(corner_radius - inset, 0.0f), std::min(high.x - low.x, high.y - low.y) * 0.5f);
            if (radius <= 0.0f)
            {
                path.points = {low, math::vec2{high.x, low.y}, high, math::vec2{low.x, high.y}};
                return path;
            }
            const math::vec2 radii{radius, radius};
            append_arc(path.points, math::vec2{high.x - radius, low.y + radius}, radii, 0.0f, pi * 0.5f);
            append_arc(path.points, math::vec2{high.x - radius, high.y - radius}, radii, pi * 0.5f, pi * 0.5f);
            append_arc(path.points, math::vec2{low.x + radius, high.y - radius}, radii, pi, pi * 0.5f);
            append_arc(path.points, math::vec2{low.x + radius, low.y + radius}, radii, pi * 1.5f, pi * 0.5f);
            path.points = distinct(path.points, true);
            return path;
        }
        case style_shape::shape_kind::ellipse:
        {
            path.closed = true;
            const math::vec2 radii = center - math::vec2{inset, inset};
            if (radii.x <= 0.0f || radii.y <= 0.0f)
            {
                return path;
            }
            append_arc(path.points, center, radii, 0.0f, 2.0f * pi);
            path.points = distinct(path.points, true);
            return path;
        }
        case style_shape::shape_kind::arc:
        {
            const math::vec2 radii = center - math::vec2{inset, inset};
            const float sweep =
                std::clamp(shape.arc_sweep, -2.0f * pi, 2.0f * pi) * std::clamp(shape.value, 0.0f, 1.0f);
            if (radii.x <= 0.0f || radii.y <= 0.0f || std::abs(sweep) <= 1e-4f)
            {
                return path;
            }
            append_arc(path.points, center, radii, shape.arc_start, sweep);
            // A whole turn closes on itself, a ring with no ends.
            path.closed = std::abs(sweep) >= 2.0f * pi - 1e-4f;
            path.points = distinct(path.points, path.closed);
            return path;
        }
        case style_shape::shape_kind::line:
        case style_shape::shape_kind::polygon:
        {
            path.closed = shape.kind == style_shape::shape_kind::polygon;
            for (const math::vec2& point : shape.points)
            {
                path.points.push_back(point * size);
            }
            path.points = distinct(path.points, path.closed);
            return path;
        }
        }
        return path;
    }

    void fill_path(shape_mesh& mesh, const std::vector<math::vec2>& source, const assets::color& color, float fringe)
    {
        std::vector<math::vec2> points = distinct(source, true);
        if (points.size() < 3 || color.a == 0)
        {
            return;
        }
        if (signed_area(points) < 0.0f)
        {
            std::reverse(points.begin(), points.end());
        }
        if (fringe <= 0.0f)
        {
            triangulate(mesh, points, color);
            return;
        }
        // Anticlockwise with y up, a point's left side is inside: the core inset by half the fringe, the band out
        // to half the fringe past the edge.
        const std::vector<math::vec2> miter = miters(points, true);
        const std::vector<math::vec2> core = offset(points, miter, fringe * 0.5f);
        triangulate(mesh, core, color);
        add_band(mesh, core, color, offset(points, miter, -fringe * 0.5f), with_alpha(color, 0.0f), true);
    }

    void stroke_path(shape_mesh& mesh,
                     const shape_path& path,
                     float width,
                     style_shape::line_cap cap,
                     const assets::color& color,
                     float fringe)
    {
        std::vector<math::vec2> points = distinct(path.points, path.closed);
        if (points.size() < 2 || width <= 0.0f || color.a == 0 || (path.closed && points.size() < 3))
        {
            return;
        }
        fringe = std::max(fringe, 0.0f);
        const float half = width * 0.5f;
        // A stroke thinner than the fringe fades by its width instead of thinning further.
        const assets::color core_color = fringe > 0.0f && width < fringe ? with_alpha(color, width / fringe) : color;
        const assets::color clear = with_alpha(color, 0.0f);
        const float inner = std::max(half - fringe * 0.5f, 0.0f);
        const float outer = half + fringe * 0.5f;

        if (!path.closed)
        {
            // The ends: squared off by half the width, or held back (and the fringe pushed out) by half the fringe.
            const math::vec2 head = normalized(points[1] - points[0]);
            const math::vec2 tail = normalized(points.back() - points[points.size() - 2]);
            const float extend = cap == style_shape::line_cap::square ? half : 0.0f;
            points.front() = points.front() - head * extend;
            points.back() = points.back() + tail * extend;
        }
        const std::vector<math::vec2> miter = miters(points, path.closed);
        std::vector<math::vec2> left_core = offset(points, miter, inner);
        std::vector<math::vec2> right_core = offset(points, miter, -inner);
        std::vector<math::vec2> left_edge = offset(points, miter, outer);
        std::vector<math::vec2> right_edge = offset(points, miter, -outer);
        const bool butt = !path.closed && cap != style_shape::line_cap::round && fringe > 0.0f;
        if (butt)
        {
            const math::vec2 head = normalized(points[1] - points[0]);
            const math::vec2 tail = normalized(points.back() - points[points.size() - 2]);
            const float pull = fringe * 0.5f;
            left_core.front() += head * pull;
            right_core.front() += head * pull;
            left_core.back() -= tail * pull;
            right_core.back() -= tail * pull;
            left_edge.front() -= head * pull;
            right_edge.front() -= head * pull;
            left_edge.back() += tail * pull;
            right_edge.back() += tail * pull;
        }
        add_band(mesh, left_core, core_color, right_core, core_color, path.closed);
        if (fringe > 0.0f)
        {
            add_band(mesh, left_edge, clear, left_core, core_color, path.closed);
            add_band(mesh, right_core, core_color, right_edge, clear, path.closed);
        }
        if (path.closed)
        {
            return;
        }
        if (butt)
        {
            // The fringe across each end.
            add_band(mesh,
                     {left_core.front(), right_core.front()},
                     core_color,
                     {left_edge.front(), right_edge.front()},
                     clear,
                     false);
            add_band(mesh,
                     {left_core.back(), right_core.back()},
                     core_color,
                     {left_edge.back(), right_edge.back()},
                     clear,
                     false);
        }
        if (cap != style_shape::line_cap::round)
        {
            return;
        }
        // A half disc at each end, from the left row round to the right one, its fringe a band around it.
        const int segments = std::max(arc_segments(outer, pi), 2);
        const struct
        {
            math::vec2 tip;
            math::vec2 out;
            math::vec2 normal;
        } ends[] = {{points.back(), normalized(points.back() - points[points.size() - 2]), miter.back()},
                    {points.front(), normalized(points.front() - points[1]), -miter.front()}};
        for (const auto& end : ends)
        {
            std::vector<math::vec2> core_ring{end.tip + end.normal * inner};
            std::vector<math::vec2> edge_ring{end.tip + end.normal * outer};
            for (const math::vec2& point : round_cap(end.tip, end.out, end.normal, inner, segments))
            {
                core_ring.push_back(point);
            }
            for (const math::vec2& point : round_cap(end.tip, end.out, end.normal, outer, segments))
            {
                edge_ring.push_back(point);
            }
            core_ring.push_back(end.tip - end.normal * inner);
            edge_ring.push_back(end.tip - end.normal * outer);
            const std::uint32_t tip = add_vertex(mesh, end.tip, core_color);
            const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
            for (const math::vec2& point : core_ring)
            {
                add_vertex(mesh, point, core_color);
            }
            for (std::size_t index = 0; index + 1 < core_ring.size(); ++index)
            {
                add_triangle(
                    mesh, tip, base + static_cast<std::uint32_t>(index), base + static_cast<std::uint32_t>(index + 1));
            }
            if (fringe > 0.0f)
            {
                add_band(mesh, core_ring, core_color, edge_ring, clear, false);
            }
        }
    }

    shape_mesh tessellate_shape(const style_shape& shape, math::vec2 size, const shape_paint& paint, float fringe)
    {
        shape_mesh mesh;
        if (size.x <= 0.0f || size.y <= 0.0f)
        {
            return mesh;
        }
        const bool stroked = paint.stroke && paint.stroke->a > 0 && paint.stroke_width > 0.0f;
        const float width = stroked ? paint.stroke_width : 0.0f;
        const bool arc = shape.kind == style_shape::shape_kind::arc;
        const bool on_points =
            shape.kind == style_shape::shape_kind::line || shape.kind == style_shape::shape_kind::polygon;
        if (paint.fill && paint.fill->a > 0 && shape.kind != style_shape::shape_kind::line)
        {
            if (arc)
            {
                // An arc fills the pie it sweeps, out to its stroke's outer edge.
                const shape_path rim = shape_outline(shape, size, paint.corner_radius, 0.0f);
                if (!rim.points.empty())
                {
                    std::vector<math::vec2> pie = rim.points;
                    if (!rim.closed)
                    {
                        pie.insert(pie.begin(), size * 0.5f);
                    }
                    fill_path(mesh, pie, *paint.fill, fringe);
                }
            }
            else
            {
                fill_path(mesh, shape_outline(shape, size, paint.corner_radius, 0.0f).points, *paint.fill, fringe);
            }
        }
        if (stroked)
        {
            // A rect's, an ellipse's and an arc's stroke lies inside the box; a line's and a polygon's on its points.
            const shape_path path = shape_outline(shape, size, paint.corner_radius, on_points ? 0.0f : width * 0.5f);
            stroke_path(mesh, path, width, shape.cap, *paint.stroke, fringe);
        }
        return mesh;
    }
} // namespace rendering_engine::ui
