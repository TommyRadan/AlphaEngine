// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/bvh.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include <core/math/math.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        math::vec3 lowest(const math::vec3& a, const math::vec3& b)
        {
            return math::vec3{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
        }

        math::vec3 highest(const math::vec3& a, const math::vec3& b)
        {
            return math::vec3{std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
        }

        float axis_of(const math::vec3& v, int axis)
        {
            return v.data()[axis];
        }

        struct box
        {
            math::vec3 min{std::numeric_limits<float>::max()};
            math::vec3 max{-std::numeric_limits<float>::max()};

            void grow(const math::vec3& point)
            {
                min = lowest(min, point);
                max = highest(max, point);
            }

            void grow(const box& other)
            {
                min = lowest(min, other.min);
                max = highest(max, other.max);
            }

            bool empty() const
            {
                return min.x > max.x;
            }

            float area() const
            {
                if (empty())
                {
                    return 0.0f;
                }
                const math::vec3 extent = max - min;
                return 2.0f * (extent.x * extent.y + extent.y * extent.z + extent.z * extent.x);
            }
        };

        struct builder
        {
            std::span<const bvh_triangle> triangles;
            const bvh_options& options;
            std::vector<box> bounds;
            std::vector<math::vec3> centroids;
            bvh tree;

            box bounds_of(uint32_t first, uint32_t count) const
            {
                box result;
                for (uint32_t i = first; i < first + count; ++i)
                {
                    result.grow(bounds[tree.triangles[i]]);
                }
                return result;
            }

            // The bins of one axis, kept across splits.
            std::vector<box> bin_boxes;
            std::vector<uint32_t> bin_counts;
            std::vector<float> right_cost;

            // The best split of a node's triangles: the axis and plane, by
            // binned centroids, whose two halves cost least by area, or none
            // when no split beats keeping them together.
            bool split(uint32_t first, uint32_t count, const box& node_box, uint32_t& middle)
            {
                box centroid_box;
                for (uint32_t i = first; i < first + count; ++i)
                {
                    centroid_box.grow(centroids[tree.triangles[i]]);
                }
                const uint32_t bin_count = std::max(options.bins, 2u);
                float best_cost = node_box.area() * static_cast<float>(count);
                int best_axis = -1;
                uint32_t best_plane = 0;
                for (int axis = 0; axis < 3; ++axis)
                {
                    const float low = axis_of(centroid_box.min, axis);
                    const float high = axis_of(centroid_box.max, axis);
                    if (!(high > low))
                    {
                        continue;
                    }
                    bin_boxes.assign(bin_count, box{});
                    bin_counts.assign(bin_count, 0);
                    const float scale = static_cast<float>(bin_count) / (high - low);
                    for (uint32_t i = first; i < first + count; ++i)
                    {
                        const uint32_t triangle = tree.triangles[i];
                        const auto bin = std::min(
                            static_cast<uint32_t>((axis_of(centroids[triangle], axis) - low) * scale), bin_count - 1);
                        bin_boxes[bin].grow(bounds[triangle]);
                        ++bin_counts[bin];
                    }
                    // Sweep the planes between the bins from both ends.
                    right_cost.assign(bin_count, 0.0f);
                    box right;
                    uint32_t right_count = 0;
                    for (uint32_t bin = bin_count - 1; bin > 0; --bin)
                    {
                        right.grow(bin_boxes[bin]);
                        right_count += bin_counts[bin];
                        right_cost[bin] = right.area() * static_cast<float>(right_count);
                    }
                    box left;
                    uint32_t left_count = 0;
                    for (uint32_t plane = 1; plane < bin_count; ++plane)
                    {
                        left.grow(bin_boxes[plane - 1]);
                        left_count += bin_counts[plane - 1];
                        if (left_count == 0 || left_count == count)
                        {
                            continue;
                        }
                        const float cost = left.area() * static_cast<float>(left_count) + right_cost[plane];
                        if (cost < best_cost)
                        {
                            best_cost = cost;
                            best_axis = axis;
                            best_plane = plane;
                        }
                    }
                }
                if (best_axis < 0)
                {
                    return false;
                }
                const float low = axis_of(centroid_box.min, best_axis);
                const float scale = static_cast<float>(bin_count) / (axis_of(centroid_box.max, best_axis) - low);
                const auto begin = tree.triangles.begin() + first;
                const auto end = begin + count;
                const auto divide = std::stable_partition(
                    begin,
                    end,
                    [&](uint32_t triangle)
                    {
                        const auto bin =
                            std::min(static_cast<uint32_t>((axis_of(centroids[triangle], best_axis) - low) * scale),
                                     bin_count - 1);
                        return bin < best_plane;
                    });
                middle = first + static_cast<uint32_t>(divide - begin);
                return middle > first && middle < first + count;
            }

            void build(uint32_t node, uint32_t first, uint32_t count, uint32_t depth)
            {
                const box node_box = bounds_of(first, count);
                tree.nodes[node].min = node_box.min;
                tree.nodes[node].max = node_box.max;
                tree.depth = std::max(tree.depth, depth);
                uint32_t middle = 0;
                if (count <= options.max_leaf_triangles || depth >= options.max_depth ||
                    !split(first, count, node_box, middle))
                {
                    tree.nodes[node].first = first;
                    tree.nodes[node].count = count;
                    return;
                }
                const auto left = static_cast<uint32_t>(tree.nodes.size());
                tree.nodes.emplace_back();
                tree.nodes.emplace_back();
                tree.nodes[node].first = left;
                tree.nodes[node].count = 0;
                build(left, first, middle - first, depth + 1);
                build(left + 1, middle, first + count - middle, depth + 1);
            }
        };

        // The distance along the ray to triangle @p t, from either side, or
        // a negative value when it misses (Moller and Trumbore).
        float hit_distance(const bvh_triangle& t, const math::vec3& origin, const math::vec3& direction)
        {
            constexpr float parallel = 1e-12f;
            const math::vec3 edge1 = t.b - t.a;
            const math::vec3 edge2 = t.c - t.a;
            const math::vec3 p = math::cross(direction, edge2);
            const float determinant = math::dot(edge1, p);
            if (std::fabs(determinant) < parallel)
            {
                return -1.0f;
            }
            const float inverse = 1.0f / determinant;
            const math::vec3 s = origin - t.a;
            const float u = math::dot(s, p) * inverse;
            if (u < 0.0f || u > 1.0f)
            {
                return -1.0f;
            }
            const math::vec3 q = math::cross(s, edge1);
            const float v = math::dot(direction, q) * inverse;
            if (v < 0.0f || u + v > 1.0f)
            {
                return -1.0f;
            }
            return math::dot(edge2, q) * inverse;
        }

        // Whether the ray meets the box between @p near and @p far.
        bool hits_box(const bvh_node& node, const math::vec3& origin, const math::vec3& inverse, float near, float far)
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                float t0 = (axis_of(node.min, axis) - axis_of(origin, axis)) * axis_of(inverse, axis);
                float t1 = (axis_of(node.max, axis) - axis_of(origin, axis)) * axis_of(inverse, axis);
                if (t0 > t1)
                {
                    std::swap(t0, t1);
                }
                near = std::max(near, t0);
                far = std::min(far, t1);
                if (near > far)
                {
                    return false;
                }
            }
            return true;
        }
    } // namespace

    bvh build_bvh(std::span<const bvh_triangle> triangles, const bvh_options& options)
    {
        builder state{triangles, options, {}, {}, {}};
        state.bounds.resize(triangles.size());
        state.centroids.resize(triangles.size());
        const auto finite = [](const math::vec3& v)
        { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        for (std::size_t i = 0; i < triangles.size(); ++i)
        {
            const bvh_triangle& t = triangles[i];
            if (!finite(t.a) || !finite(t.b) || !finite(t.c))
            {
                continue;
            }
            box& bounds = state.bounds[i];
            bounds.grow(t.a);
            bounds.grow(t.b);
            bounds.grow(t.c);
            state.centroids[i] = (t.a + t.b + t.c) / 3.0f;
            state.tree.triangles.push_back(static_cast<uint32_t>(i));
        }
        if (state.tree.triangles.empty())
        {
            return {};
        }
        state.tree.nodes.reserve(state.tree.triangles.size() * 2);
        state.tree.nodes.emplace_back();
        state.build(0, 0, static_cast<uint32_t>(state.tree.triangles.size()), 0);
        return std::move(state.tree);
    }

    std::optional<bvh_hit> intersect_bvh(const bvh& tree,
                                         std::span<const bvh_triangle> triangles,
                                         const core::math::vec3& origin,
                                         const core::math::vec3& direction,
                                         float min_distance,
                                         float max_distance)
    {
        if (tree.nodes.empty())
        {
            return std::nullopt;
        }
        const auto inverse_of = [](float value) { return value != 0.0f ? 1.0f / value : 1e30f; };
        const math::vec3 inverse{inverse_of(direction.x), inverse_of(direction.y), inverse_of(direction.z)};
        std::optional<bvh_hit> nearest;
        float far = max_distance;
        std::vector<uint32_t> stack{0};
        while (!stack.empty())
        {
            const bvh_node& node = tree.nodes[stack.back()];
            stack.pop_back();
            if (!hits_box(node, origin, inverse, min_distance, far))
            {
                continue;
            }
            if (node.count == 0)
            {
                stack.push_back(node.first + 1);
                stack.push_back(node.first);
                continue;
            }
            for (uint32_t i = node.first; i < node.first + node.count; ++i)
            {
                const uint32_t triangle = tree.triangles[i];
                const float distance = hit_distance(triangles[triangle], origin, direction);
                if (distance >= min_distance && distance < far)
                {
                    far = distance;
                    nearest = bvh_hit{triangle, distance};
                }
            }
        }
        return nearest;
    }
} // namespace assets
