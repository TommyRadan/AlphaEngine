// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wireframe_edges.hpp
 * @brief The edges of indexed triangles as a line list, for a wireframe draw
 *        on a device that rasterizes no polygon as lines (WebGPU).
 *
 * A device without @c gpu::device_features::fill_mode_non_solid draws a
 * wireframe material's pipelines as line lists (@ref draws_wireframe_as_lines)
 * over the edges of the triangles the draw would have filled: each triangle
 * (a, b, c) becomes the lines (a, b), (b, c) and (c, a), an edge two
 * triangles share drawn twice, over the same pixels. A line has no face to
 * cull, so the edges of faces turned away show as well, where a line
 * polygon mode drops them with their faces. @ref wireframe_edges
 * writes a run of triangles' edges into a buffer of its own on the GPU
 * (@c shaders/passes/wireframe_edges.hlsl), the first frame a draw asks for
 * it, and keeps it while a draw asks for it again.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct device_features;
        struct command_encoder;
    } // namespace gpu

    /** @brief Whether a device draws a wireframe material as line lists over its edges. */
    bool draws_wireframe_as_lines(const gpu::device_features& features) noexcept;

    /**
     * @brief Writes into @p edges the line list of @p triangles' edges: each
     *        whole triangle's three, in its winding. The CPU twin of
     *        @c shaders/passes/wireframe_edges.hlsl.
     */
    void triangle_edges(std::span<const uint32_t> triangles, std::vector<uint32_t>& edges);

    /** @brief One wireframe edge dispatch's parameters, as @c Params (wireframe_edges.hlsl) reads them. */
    struct gpu_wireframe_edge_params
    {
        uint32_t first_index{0};
        uint32_t triangle_count{0};
        uint32_t padding0{0};
        uint32_t padding1{0};
    };
    static_assert(sizeof(gpu_wireframe_edge_params) == 16, "the parameters are one uvec4");

    /** @brief The line lists of the triangle runs the frame's wireframe draws ask for. */
    class wireframe_edges
    {
    public:
        /** @brief A run of triangles' edges, as a draw reads them: from index 0 of @ref buffer. */
        struct edges
        {
            gpu::buffer buffer{};
            uint32_t index_count{0};
        };

        /** @brief Frames a run's edges are kept after the last draw that asked for them. */
        static constexpr uint64_t idle_frames = 120;

        wireframe_edges() = default;
        wireframe_edges(const wireframe_edges&) = delete;
        wireframe_edges& operator=(const wireframe_edges&) = delete;
        ~wireframe_edges() = default;

        /**
         * @brief The edges of @p index_count indices of @p indices from
         *        @p first_index, written by the next @ref record when the
         *        run is new; none where the device runs no compute or the
         *        kernel could not be built.
         */
        edges prepare(gpu::device& device, gpu::buffer indices, uint32_t first_index, uint32_t index_count);

        /** @brief Records the frame's new runs' dispatches into @p encoder, ahead of any draw. */
        void record(gpu::device& device, gpu::command_encoder& encoder);

        /** @brief Frees the runs no draw asked for in @ref idle_frames frames; called once a frame. */
        void end_frame(gpu::device& device);

        /** @brief Destroys every buffer, group and pipeline. */
        void quit(gpu::device& device);

        /** @brief Runs whose edges are kept. */
        std::size_t size() const noexcept
        {
            return m_runs.size();
        }

    private:
        struct run
        {
            gpu::buffer indices{};
            uint32_t first_index{0};
            uint32_t index_count{0};
            gpu::buffer edges{};
            uint64_t last_used{0};
            bool written{false};
        };

        bool ensure_pipeline(gpu::device& device);

        std::vector<run> m_runs;
        uint64_t m_frame{0};
        bool m_pipeline_tried{false};
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
    };
} // namespace rendering_engine
