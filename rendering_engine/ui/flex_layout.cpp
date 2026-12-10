// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/flex_layout.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

#include <yoga/Yoga.h>

namespace rendering_engine::ui
{
    namespace
    {
        namespace math = core::math;

        struct layout_run;

        // What a Yoga node's context points at: the run and the node's index.
        struct node_ref
        {
            layout_run* run{nullptr};
            std::size_t index{0};
        };

        // The state of one layout_container call.
        struct layout_run
        {
            std::span<const layout_node> nodes;
            std::vector<std::vector<std::size_t>> children;
            const layout_measure* measure{nullptr};
            float pixels_per_point{1.0f};
            std::vector<std::optional<layout_box>> boxes;
            // Stable addresses for the Yoga nodes' contexts.
            std::vector<std::unique_ptr<node_ref>> refs;
        };

        float snap(float value, float pixels_per_point)
        {
            return pixels_per_point > 0.0f ? std::round(value * pixels_per_point) / pixels_per_point : value;
        }

        const computed_style& style_of(const layout_run& run, std::size_t index)
        {
            return *run.nodes[index].style;
        }

        std::optional<float> points_of(const style_length& length)
        {
            return length.kind == style_length::unit::points ? std::optional<float>{length.value} : std::nullopt;
        }

        // A node's content size from the game's measure, or nothing.
        std::optional<math::vec2>
        measured(const layout_run& run, std::size_t index, std::optional<float> width, std::optional<float> height)
        {
            if (run.measure == nullptr || !*run.measure)
            {
                return std::nullopt;
            }
            return (*run.measure)(index, width, height);
        }

        // The size a node in a grid cell @p cell_width wide takes: its style's, its content's, or its own rect's.
        math::vec2 preferred_size(layout_run& run, std::size_t index, std::optional<float> cell_width)
        {
            const layout_node& node = run.nodes[index];
            const computed_style& style = *node.style;
            const std::optional<float> style_width = points_of(style.width);
            const std::optional<float> style_height = points_of(style.height);
            const std::optional<float> width = style_width ? style_width : cell_width;
            if (is_layout_container(style))
            {
                const std::vector<std::optional<layout_box>> inner =
                    layout_container(run.nodes, index, width, style_height, *run.measure, run.pixels_per_point);
                return inner[index] ? inner[index]->size : node.size;
            }
            math::vec2 size = node.size;
            if (const std::optional<math::vec2> content = measured(run, index, width, style_height))
            {
                size = *content;
            }
            if (width)
            {
                size.x = *width;
            }
            if (style_height)
            {
                size.y = *style_height;
            }
            return size;
        }

        // A grid's cells for a content box @p width wide (nothing: as wide as its widest child needs).
        struct grid_cells
        {
            float cell_width{0.0f};
            std::vector<std::size_t> items;
            std::vector<layout_box> boxes;
            math::vec2 content{0.0f, 0.0f};
        };

        grid_cells lay_out_grid(layout_run& run, std::size_t grid, std::optional<float> width)
        {
            const computed_style& style = style_of(run, grid);
            grid_cells out;
            for (const std::size_t child : run.children[grid])
            {
                if (is_in_flow(run.nodes, child))
                {
                    out.items.push_back(child);
                }
            }
            const float column_gap = style.column_gap;
            std::size_t columns = style.grid_columns > 0 ? static_cast<std::size_t>(style.grid_columns) : 1;
            if (width)
            {
                if (style.grid_columns <= 0 && style.grid_min_column_width > 0.0f)
                {
                    const float fit = std::floor((*width + column_gap) / (style.grid_min_column_width + column_gap));
                    columns = static_cast<std::size_t>(std::max(fit, 1.0f));
                }
                out.cell_width = std::max(
                    (*width - column_gap * static_cast<float>(columns - 1)) / static_cast<float>(columns), 0.0f);
            }
            else
            {
                out.cell_width = style.grid_min_column_width;
                for (const std::size_t item : out.items)
                {
                    out.cell_width = std::max(out.cell_width, preferred_size(run, item, std::nullopt).x);
                }
            }

            float row_top = 0.0f;
            std::size_t row_start = 0;
            while (row_start < out.items.size())
            {
                const std::size_t row_end = std::min(row_start + columns, out.items.size());
                float row_height = 0.0f;
                std::vector<math::vec2> sizes;
                for (std::size_t item = row_start; item < row_end; ++item)
                {
                    sizes.push_back(preferred_size(run, out.items[item], out.cell_width));
                    row_height = std::max(row_height, sizes.back().y);
                }
                for (std::size_t item = row_start; item < row_end; ++item)
                {
                    const computed_style& child = style_of(run, out.items[item]);
                    const std::size_t column = item - row_start;
                    layout_box box;
                    box.position = math::vec2{static_cast<float>(column) * (out.cell_width + column_gap), row_top};
                    box.size = math::vec2{points_of(child.width) ? sizes[item - row_start].x : out.cell_width,
                                          points_of(child.height) ? sizes[item - row_start].y : row_height};
                    out.boxes.push_back(box);
                }
                row_top += row_height;
                row_start = row_end;
                if (row_start < out.items.size())
                {
                    row_top += style.row_gap;
                }
            }
            const std::size_t used = std::clamp<std::size_t>(out.items.size(), 1, columns);
            const float natural_width =
                out.cell_width * static_cast<float>(used) + column_gap * static_cast<float>(used - 1);
            out.content = math::vec2{width ? *width : natural_width, row_top};
            return out;
        }

        void merge(layout_run& run, const std::vector<std::optional<layout_box>>& inner, std::size_t except)
        {
            for (std::size_t index = 0; index < inner.size(); ++index)
            {
                if (index != except && inner[index])
                {
                    run.boxes[index] = inner[index];
                }
            }
        }

        // Places a grid's children in its box @p size points large.
        void place_grid(layout_run& run, std::size_t grid, math::vec2 size)
        {
            const computed_style& style = style_of(run, grid);
            const box_sides& padding = style.padding;
            const grid_cells cells = lay_out_grid(run, grid, size.x - padding.left - padding.right);
            for (std::size_t item = 0; item < cells.items.size(); ++item)
            {
                const std::size_t child = cells.items[item];
                layout_box box = cells.boxes[item];
                box.position = math::vec2{snap(box.position.x + padding.left, run.pixels_per_point),
                                          snap(box.position.y + padding.top, run.pixels_per_point)};
                box.size = math::vec2{snap(box.size.x, run.pixels_per_point), snap(box.size.y, run.pixels_per_point)};
                run.boxes[child] = box;
                if (is_layout_container(style_of(run, child)))
                {
                    merge(
                        run,
                        layout_container(run.nodes, child, box.size.x, box.size.y, *run.measure, run.pixels_per_point),
                        child);
                }
            }
        }

        std::optional<float> constraint(float value, YGMeasureMode mode)
        {
            return mode == YGMeasureModeUndefined || std::isnan(value) ? std::nullopt : std::optional<float>{value};
        }

        YGSize measure_leaf(
            YGNodeConstRef node, float width, YGMeasureMode width_mode, float height, YGMeasureMode height_mode)
        {
            const auto* ref = static_cast<const node_ref*>(YGNodeGetContext(node));
            const layout_node& entry = ref->run->nodes[ref->index];
            const std::optional<math::vec2> content =
                measured(*ref->run, ref->index, constraint(width, width_mode), constraint(height, height_mode));
            const math::vec2 size = content.value_or(entry.size);
            return YGSize{size.x, size.y};
        }

        YGSize measure_grid(YGNodeConstRef node, float width, YGMeasureMode width_mode, float, YGMeasureMode)
        {
            const auto* ref = static_cast<const node_ref*>(YGNodeGetContext(node));
            const grid_cells cells = lay_out_grid(*ref->run, ref->index, constraint(width, width_mode));
            return YGSize{cells.content.x, cells.content.y};
        }

        YGAlign align_of(flex_align value)
        {
            switch (value)
            {
            case flex_align::automatic:
                return YGAlignAuto;
            case flex_align::flex_start:
                return YGAlignFlexStart;
            case flex_align::center:
                return YGAlignCenter;
            case flex_align::flex_end:
                return YGAlignFlexEnd;
            case flex_align::stretch:
                return YGAlignStretch;
            case flex_align::baseline:
                return YGAlignBaseline;
            case flex_align::space_between:
                return YGAlignSpaceBetween;
            case flex_align::space_around:
                return YGAlignSpaceAround;
            case flex_align::space_evenly:
                return YGAlignSpaceEvenly;
            }
            return YGAlignAuto;
        }

        YGJustify justify_of(flex_align value)
        {
            switch (value)
            {
            case flex_align::center:
                return YGJustifyCenter;
            case flex_align::flex_end:
                return YGJustifyFlexEnd;
            case flex_align::space_between:
                return YGJustifySpaceBetween;
            case flex_align::space_around:
                return YGJustifySpaceAround;
            case flex_align::space_evenly:
                return YGJustifySpaceEvenly;
            default:
                return YGJustifyFlexStart;
            }
        }

        YGFlexDirection direction_of(flex_direction value)
        {
            switch (value)
            {
            case flex_direction::row:
                return YGFlexDirectionRow;
            case flex_direction::row_reverse:
                return YGFlexDirectionRowReverse;
            case flex_direction::column:
                return YGFlexDirectionColumn;
            case flex_direction::column_reverse:
                return YGFlexDirectionColumnReverse;
            }
            return YGFlexDirectionRow;
        }

        YGWrap wrap_of(flex_wrap value)
        {
            switch (value)
            {
            case flex_wrap::wrap:
                return YGWrapWrap;
            case flex_wrap::wrap_reverse:
                return YGWrapWrapReverse;
            default:
                return YGWrapNoWrap;
            }
        }

        // Sets a length through Yoga's setters for points, a percentage and auto; nothing for an unset one.
        template<typename Points, typename Percent, typename Auto>
        void set_length(YGNodeRef node, const style_length& length, Points points, Percent percent, Auto automatic)
        {
            switch (length.kind)
            {
            case style_length::unit::points:
                points(node, length.value);
                break;
            case style_length::unit::percent:
                percent(node, length.value);
                break;
            case style_length::unit::automatic:
                automatic(node);
                break;
            case style_length::unit::unset:
                break;
            }
        }

        void set_edges(YGNodeRef node, const box_sides& sides, void (*set)(YGNodeRef, YGEdge, float))
        {
            set(node, YGEdgeTop, sides.top);
            set(node, YGEdgeRight, sides.right);
            set(node, YGEdgeBottom, sides.bottom);
            set(node, YGEdgeLeft, sides.left);
        }

        void set_inset(YGNodeRef node, YGEdge edge, const style_length& length)
        {
            if (length.kind == style_length::unit::points)
            {
                YGNodeStyleSetPosition(node, edge, length.value);
            }
            else if (length.kind == style_length::unit::percent)
            {
                YGNodeStyleSetPositionPercent(node, edge, length.value);
            }
        }

        YGNodeRef build(layout_run& run, YGConfigRef config, std::size_t index, bool root)
        {
            YGNodeRef node = YGNodeNewWithConfig(config);
            auto ref = std::make_unique<node_ref>(node_ref{&run, index});
            YGNodeSetContext(node, ref.get());
            run.refs.push_back(std::move(ref));

            const layout_node& entry = run.nodes[index];
            const computed_style& style = *entry.style;
            const bool container = is_layout_container(style);
            if (!root)
            {
                YGNodeStyleSetFlexGrow(node, style.grow);
                YGNodeStyleSetFlexShrink(node, style.shrink);
                set_length(node,
                           style.basis,
                           YGNodeStyleSetFlexBasis,
                           YGNodeStyleSetFlexBasisPercent,
                           YGNodeStyleSetFlexBasisAuto);
                YGNodeStyleSetAlignSelf(node, align_of(style.align_self));
                set_edges(node, style.margin, YGNodeStyleSetMargin);
                YGNodeStyleSetPositionType(
                    node, style.position == position_mode::absolute ? YGPositionTypeAbsolute : YGPositionTypeRelative);
                set_inset(node, YGEdgeLeft, style.left);
                set_inset(node, YGEdgeTop, style.top);
                set_inset(node, YGEdgeRight, style.right);
                set_inset(node, YGEdgeBottom, style.bottom);
                set_length(node, style.width, YGNodeStyleSetWidth, YGNodeStyleSetWidthPercent, YGNodeStyleSetWidthAuto);
                set_length(
                    node, style.height, YGNodeStyleSetHeight, YGNodeStyleSetHeightPercent, YGNodeStyleSetHeightAuto);
                const bool content_sized = container || (run.measure != nullptr && *run.measure);
                if (!content_sized && style.width.kind == style_length::unit::unset)
                {
                    YGNodeStyleSetWidth(node, entry.size.x);
                }
                if (!content_sized && style.height.kind == style_length::unit::unset)
                {
                    YGNodeStyleSetHeight(node, entry.size.y);
                }
            }
            set_length(node, style.min_width, YGNodeStyleSetMinWidth, YGNodeStyleSetMinWidthPercent, [](YGNodeRef) {});
            set_length(
                node, style.min_height, YGNodeStyleSetMinHeight, YGNodeStyleSetMinHeightPercent, [](YGNodeRef) {});
            set_length(node, style.max_width, YGNodeStyleSetMaxWidth, YGNodeStyleSetMaxWidthPercent, [](YGNodeRef) {});
            set_length(
                node, style.max_height, YGNodeStyleSetMaxHeight, YGNodeStyleSetMaxHeightPercent, [](YGNodeRef) {});
            if (style.aspect_ratio > 0.0f)
            {
                YGNodeStyleSetAspectRatio(node, style.aspect_ratio);
            }

            if (style.display == display_mode::flex)
            {
                YGNodeStyleSetFlexDirection(node, direction_of(style.direction));
                YGNodeStyleSetFlexWrap(node, wrap_of(style.wrap));
                YGNodeStyleSetJustifyContent(node, justify_of(style.justify_content));
                YGNodeStyleSetAlignItems(node, align_of(style.align_items));
                YGNodeStyleSetAlignContent(node, align_of(style.align_content));
                YGNodeStyleSetGap(node, YGGutterRow, style.row_gap);
                YGNodeStyleSetGap(node, YGGutterColumn, style.column_gap);
                set_edges(node, style.padding, YGNodeStyleSetPadding);
                for (const std::size_t child : run.children[index])
                {
                    if (is_in_flow(run.nodes, child))
                    {
                        YGNodeInsertChild(node, build(run, config, child, false), YGNodeGetChildCount(node));
                    }
                }
            }
            else if (style.display == display_mode::grid)
            {
                set_edges(node, style.padding, YGNodeStyleSetPadding);
                YGNodeSetMeasureFunc(node, measure_grid);
            }
            else if (run.measure != nullptr && *run.measure)
            {
                YGNodeSetMeasureFunc(node, measure_leaf);
            }
            return node;
        }

        // Reads the boxes Yoga gave the children of the flex container @p node, and lays out the grids among them.
        void read(layout_run& run, YGNodeRef node)
        {
            const std::size_t count = YGNodeGetChildCount(node);
            for (std::size_t position = 0; position < count; ++position)
            {
                const YGNodeRef child = YGNodeGetChild(node, position);
                const auto* ref = static_cast<const node_ref*>(YGNodeGetContext(child));
                layout_box box;
                box.position = math::vec2{YGNodeLayoutGetLeft(child), YGNodeLayoutGetTop(child)};
                box.size = math::vec2{YGNodeLayoutGetWidth(child), YGNodeLayoutGetHeight(child)};
                run.boxes[ref->index] = box;
                const computed_style& style = style_of(run, ref->index);
                if (style.display == display_mode::flex)
                {
                    read(run, child);
                }
                else if (style.display == display_mode::grid)
                {
                    place_grid(run, ref->index, box.size);
                }
            }
        }
    } // namespace

    bool is_layout_container(const computed_style& style)
    {
        return style.display == display_mode::flex || style.display == display_mode::grid;
    }

    bool is_in_flow(std::span<const layout_node> nodes, std::size_t index)
    {
        if (index >= nodes.size())
        {
            return false;
        }
        const std::size_t parent = nodes[index].parent;
        if (parent == layout_node::npos || parent >= nodes.size() || !is_layout_container(*nodes[parent].style))
        {
            return false;
        }
        // A grid places only the children in flow; an absolutely positioned one keeps its own rect.
        return nodes[parent].style->display == display_mode::flex ||
               nodes[index].style->position != position_mode::absolute;
    }

    std::vector<std::optional<layout_box>> layout_container(std::span<const layout_node> nodes,
                                                            std::size_t root,
                                                            std::optional<float> width,
                                                            std::optional<float> height,
                                                            const layout_measure& measure,
                                                            float pixels_per_point)
    {
        layout_run run;
        run.nodes = nodes;
        run.measure = &measure;
        run.pixels_per_point = pixels_per_point;
        run.boxes.resize(nodes.size());
        run.children.resize(nodes.size());
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            if (nodes[index].parent != layout_node::npos && nodes[index].parent < nodes.size())
            {
                run.children[nodes[index].parent].push_back(index);
            }
        }
        if (root >= nodes.size() || !is_layout_container(*nodes[root].style))
        {
            return run.boxes;
        }

        YGConfigRef config = YGConfigNew();
        YGConfigSetPointScaleFactor(config, pixels_per_point);
        YGNodeRef node = build(run, config, root, true);
        if (width)
        {
            YGNodeStyleSetWidth(node, *width);
        }
        if (height)
        {
            YGNodeStyleSetHeight(node, *height);
        }
        YGNodeCalculateLayout(node, YGUndefined, YGUndefined, YGDirectionLTR);

        const math::vec2 size{YGNodeLayoutGetWidth(node), YGNodeLayoutGetHeight(node)};
        run.boxes[root] = layout_box{math::vec2{0.0f, 0.0f}, size};
        if (nodes[root].style->display == display_mode::flex)
        {
            read(run, node);
        }
        else
        {
            place_grid(run, root, size);
        }
        YGNodeFreeRecursive(node);
        YGConfigFree(config);
        return run.boxes;
    }
} // namespace rendering_engine::ui
