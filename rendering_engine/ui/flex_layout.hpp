// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file flex_layout.hpp
 * @brief Flexbox and grid layout of a tree of UI widgets, in UI points.
 *
 * A widget whose style's @c display is @c flex or @c grid is a container:
 * it lays its children out, which are then "in flow", placed by the
 * layout rather than by their own rects. A flex container follows CSS
 * flexbox on Yoga (direction, wrap, grow, shrink, basis, justify and align,
 * gaps, padding, margins, sizes with minimum and maximum in points,
 * percentages or @c auto, absolutely positioned children by their insets,
 * aspect ratio). A grid container, which Yoga lacks, cuts its content
 * box into equal columns, @c grid-columns of them or as many as fit cells
 * @c grid-min-column-width wide, and fills them row by row, each row as
 * tall as its tallest child, its gaps between them.
 *
 * A child in flow that is no container either takes the size its style
 * names, the size its content measures (a label's wrapped text, an image
 * at its aspect: @ref layout_measure), or the size of its own rect. A
 * container sizes to its content where its own size is @c auto.
 *
 * Everything is in UI points; the boxes are rounded to whole pixels of
 * @p pixels_per_point.
 */

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    /** @brief One widget of a layout tree, in a list where a parent comes before its children. */
    struct layout_node
    {
        /** @brief Index of the parent in the list, or @c npos. */
        std::size_t parent{npos};
        /** @brief Its computed style; never null. */
        const computed_style* style{nullptr};
        /** @brief The size of its own rect, in points: what it takes in flow when nothing else sizes it. */
        core::math::vec2 size{0.0f, 0.0f};

        static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    };

    /**
     * @brief The content size, in points, of node @p node laid out at
     *        @p width and @p height (nothing for a free axis): a label's
     *        text wrapped to @p width, an image at its aspect. Nothing for a
     *        node whose content has no size of its own.
     */
    using layout_measure = std::function<std::optional<core::math::vec2>(
        std::size_t node, std::optional<float> width, std::optional<float> height)>;

    /** @brief Where a node is laid out: its top-left corner in its parent's box, and its size, in points. */
    struct layout_box
    {
        core::math::vec2 position{0.0f, 0.0f};
        core::math::vec2 size{0.0f, 0.0f};

        bool operator==(const layout_box&) const = default;
    };

    /** @brief Whether @p style makes a widget a container (@c display @c flex or @c grid). */
    ALPHA_API bool is_layout_container(const computed_style& style);

    /** @brief Whether the child @p index of @p nodes is placed by its parent's layout. */
    ALPHA_API bool is_in_flow(std::span<const layout_node> nodes, std::size_t index);

    /**
     * @brief Lays out the container @p root of @p nodes, @p width by
     *        @p height points (nothing: sized to its content), and every
     *        node in flow below it, through nested containers.
     * @return A box per node of @p nodes: the root's at (0, 0) with its
     *         size, each node in flow below it relative to its parent's
     *         box, nothing for the rest.
     */
    ALPHA_API std::vector<std::optional<layout_box>> layout_container(std::span<const layout_node> nodes,
                                                                      std::size_t root,
                                                                      std::optional<float> width,
                                                                      std::optional<float> height,
                                                                      const layout_measure& measure,
                                                                      float pixels_per_point = 1.0f);
} // namespace rendering_engine::ui
