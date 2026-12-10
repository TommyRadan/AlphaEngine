// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file bvh.hpp
 * @brief A bounding volume hierarchy over triangles, built on the CPU for a
 *        ray tracer to walk: the lightmap bake's GPU path tracer
 *        (shaders/passes/lightmap_bake.hlsl) and @ref intersect_bvh, its
 *        CPU twin.
 *
 * The hierarchy is a binary tree of boxes in one array, the root first. An
 * inner node's two children lie next to each other, the first at
 * @ref bvh_node::first; a leaf names a run of @ref bvh_node::count triangles
 * from @ref bvh_node::first in @ref bvh::triangles, the order the build put
 * the input triangles in. The build splits each node at the binned surface
 * area heuristic's best plane, so the same triangles always build the same
 * tree. No leaf lies deeper than @ref bvh_options::max_depth, so a walk's
 * stack of at most one entry more than that never overflows (the GPU
 * tracer's holds 64), and a triangle with a corner that is not finite is
 * left out of the tree.
 *
 * Besides the nearest hit along a ray, the tree answers the nearest
 * triangle to a point (@ref nearest_bvh) and how often a ray crosses the
 * surface (@ref count_bvh_crossings), which a signed distance field is
 * measured and signed by (assets/mesh_distance_field.hpp).
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief One triangle of a @ref bvh, by its corners. */
    struct bvh_triangle
    {
        core::math::vec3 a{};
        core::math::vec3 b{};
        core::math::vec3 c{};
    };

    /**
     * @brief One node of a @ref bvh: its box, and either its children (an
     *        inner node, @ref count 0) or its triangles (a leaf).
     */
    struct bvh_node
    {
        core::math::vec3 min{};
        core::math::vec3 max{};
        /** @brief An inner node's first child (the second follows it), or a leaf's first triangle. */
        uint32_t first{0};
        /** @brief A leaf's triangle count; 0 for an inner node. */
        uint32_t count{0};
    };

    /** @brief A hierarchy over triangles; see the file comment. */
    struct bvh
    {
        std::vector<bvh_node> nodes;
        /** @brief The input index of each triangle, in the order the leaves name them. */
        std::vector<uint32_t> triangles;
        /** @brief The depth of the deepest leaf, the root's 0. */
        uint32_t depth{0};
    };

    /** @brief The deepest a leaf of a @ref bvh may lie by default: below the GPU tracer's stack of 64. */
    inline constexpr uint32_t bvh_default_max_depth = 48;

    /** @brief How @ref build_bvh splits. */
    struct bvh_options
    {
        /** @brief A node with at most this many triangles is a leaf. */
        uint32_t max_leaf_triangles{4};
        /** @brief The candidate planes the surface area heuristic weighs per axis. */
        uint32_t bins{16};
        /** @brief A node this deep is a leaf, however many triangles it holds. */
        uint32_t max_depth{bvh_default_max_depth};
    };

    /** @brief The hierarchy over @p triangles, those with every corner finite; empty for none. */
    bvh build_bvh(std::span<const bvh_triangle> triangles, const bvh_options& options = {});

    /** @brief Where a ray first meets a triangle of a @ref bvh. */
    struct bvh_hit
    {
        /** @brief The input index of the triangle. */
        uint32_t triangle{0};
        /** @brief The distance along the ray's direction, in its units. */
        float distance{0.0f};
    };

    /**
     * @brief The nearest triangle of @p tree that the ray from @p origin
     *        along @p direction meets between @p min_distance and
     *        @p max_distance, from either side, or @c std::nullopt.
     */
    std::optional<bvh_hit> intersect_bvh(const bvh& tree,
                                         std::span<const bvh_triangle> triangles,
                                         const core::math::vec3& origin,
                                         const core::math::vec3& direction,
                                         float min_distance,
                                         float max_distance);

    /** @brief The triangle of a @ref bvh nearest a point, and how far it lies. */
    struct bvh_nearest
    {
        /** @brief The input index of the triangle. */
        uint32_t triangle{0};
        /** @brief The distance from the point to the triangle's nearest point. */
        float distance{0.0f};
        /** @brief The triangle's nearest point. */
        core::math::vec3 point{};
    };

    /**
     * @brief The triangle of @p tree nearest @p point within @p max_distance,
     *        or @c std::nullopt when none lies that near.
     */
    std::optional<bvh_nearest> nearest_bvh(const bvh& tree,
                                           std::span<const bvh_triangle> triangles,
                                           const core::math::vec3& point,
                                           float max_distance);

    /**
     * @brief How many triangles of @p tree the ray from @p origin along
     *        @p direction crosses, from either side, at any distance past 0.
     *
     * A point inside a closed surface sees an odd count along every ray that
     * misses the surface's edges and corners, a point outside an even one.
     */
    uint32_t count_bvh_crossings(const bvh& tree,
                                 std::span<const bvh_triangle> triangles,
                                 const core::math::vec3& origin,
                                 const core::math::vec3& direction);

    /**
     * @brief The point of triangle @p t nearest @p point (Ericson, "Real-Time
     *        Collision Detection", 5.1.5).
     */
    core::math::vec3 closest_point_on_triangle(const bvh_triangle& t, const core::math::vec3& point) noexcept;
} // namespace assets
